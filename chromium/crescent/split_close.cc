// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/split_close.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/resource_coordinator/lifecycle_unit_state.mojom.h"
#include "chrome/browser/resource_coordinator/tab_lifecycle_unit_external.h"
#include "chrome/browser/sessions/tab_restore_service_factory.h"
#include "chrome/browser/ui/browser_live_tab_context.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_delegate.h"
#include "chrome/browser/ui/unload_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/performance_manager/public/priority/priority.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/sessions/core/tab_restore_service.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_group.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/keep_loaded.h"
#include "crescent/pin_state.h"
#include "crescent/residency.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/split_close_ledger.h"
#include "crescent/tab_appearance.h"
#include "content/public/browser/navigation_controller.h"
#include "crescent/split_row.h"
#include "crescent/window_pins.h"
#include "crescent/last_tab_navigation.h"
#include "crescent/workspace_commands.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "ui/accessibility/ax_action_data.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/vector2d.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/animation/ink_drop.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/event_monitor.h"
#include "ui/views/view_utils.h"

namespace crescent {
namespace {

constexpr int kRowButtonSize = 24;
constexpr int kRowIconSize = 16;
// How far a pointer may drift and still count as resting (a double click's).
constexpr int kPointerRestSlop = 4;
// How often a close looks again at what it is waiting for: a page's old
// document to answer, or its window's own close to be called off.
constexpr base::TimeDelta kSplitCloseRetry = base::Milliseconds(100);

// The pages of `page`'s split view, in order; empty when it is in none (also
// while the tab strip is taking one apart, when a view may still ask).
std::vector<tabs::TabInterface*> PagesOf(tabs::TabInterface* page) {
  BrowserWindowInterface* window = page ? page->GetBrowserWindowInterface() : nullptr;
  TabStripModel* model = window ? window->GetTabStripModel() : nullptr;
  if (!model || model->GetIndexOfTab(page) == TabStripModel::kNoTab || !page->IsSplit() ||
      !model->ContainsSplit(*page->GetSplit()))
    return {};
  return model->GetSplitData(*page->GetSplit())->ListTabs();
}

// One split view being closed as one. What its pages owe it is in the ledger.
struct Closing {
  base::WeakPtr<BrowserWindowInterface> window;
  split_tabs::SplitTabId split;
  SplitClose how;
  // kUnload of the split view in front by the Close Tab key or "−": each page goes by the rule of a pin on its own (StaysWhenClosed, crescent/residency_policy.h), and is asked in
  // silence. Else (a menu, or a row that is not in front) its pages unload whatever they do, but for one kept loaded, and may ask; typed text holds one unless a menu asked.
  bool by_rule = false;
  bool from_menu = false;
  std::vector<base::WeakPtr<content::WebContents>> staying;  // kUnload: the pages that stay loaded
  // Its pages: those it began with and those that joined while it asked.
  std::vector<base::WeakPtr<tabs::TabInterface>> row;
  std::map<SplitCloseLedger::Page, base::WeakPtr<content::WebContents>> pages;  // those to ask
  std::unique_ptr<base::OneShotTimer> deadline;  // while pages run their unload handlers
  bool leaving = false;  // every page agreed and was told to go: Finish ends it
};

using CloseId = SplitCloseLedger::Id;

SplitCloseLedger& Ledger() {
  static base::NoDestructor<SplitCloseLedger> ledger;
  return *ledger;
}
std::map<CloseId, Closing>& Closings() {
  static base::NoDestructor<std::map<CloseId, Closing>> closings;
  return *closings;
}
Closing* Find(CloseId id) {
  const auto found = Closings().find(id);
  return found == Closings().end() ? nullptr : &found->second;
}
SplitCloseLedger::Page Key(content::WebContents* contents) {
  return reinterpret_cast<SplitCloseLedger::Page>(contents);
}

// The window is itself closing: it asks and closes its pages its own way.
bool WindowClosing(BrowserWindowInterface* window) {
  auto* unload = window ? UnloadController::From(window) : nullptr;
  return !window || (unload && unload->is_attempting_to_close_browser());
}

// Whether `page` is one of the pages the close knows of.
bool Holds(const Closing& closing, const tabs::TabInterface* page) {
  return std::ranges::any_of(closing.row, [page](const auto& other) { return other.get() == page; });
}
// Takes `page` into the close, to be asked before it is left; false when it is
// not asked (a pinned split view's page that stays loaded).
bool Join(CloseId id, Closing& closing, tabs::TabInterface* page) {
  closing.row.push_back(page->GetWeakPtr());
  content::WebContents* contents = page->GetContents();
  if (closing.how == SplitClose::kUnload &&
      !SplitPageUnloads(!SavedURL(contents).is_empty(),
                        closing.by_rule ? TabStaysWhenClosed(page).has_value()
                                        : IsKeptLoaded(contents) || (!closing.from_menu && MayHaveTypedText(page)))) {
    closing.staying.push_back(contents->GetWeakPtr());
    return false;
  }
  closing.pages[Key(contents)] = contents->GetWeakPtr();
  Ledger().Add(id, Key(contents));
  return true;
}

// The close is off: the pages that had agreed stay as they were.
void CallOff(CloseId id) {
  Closing* closing = Find(id);
  if (!closing) return;
  for (const SplitCloseLedger::Page page : Ledger().Agreed(id))
    if (content::WebContents* contents = closing->pages[page].get())
      performance_manager::priority::SetPageIsClosing(contents, /*is_closing=*/false);
  // Nor is any page of it closing as part of a split view any more, whatever another command had asked of the
  // closed-tab history meanwhile.
  if (closing->window) {
    if (auto* history = TabRestoreServiceFactory::GetForProfileIfExisting(closing->window->GetProfile())) {
      for (const auto& page : closing->row)
        if (page) history->TabCloseStopped(sessions::SessionTabHelper::IdForTab(page->GetContents()));
    }
  }
  Ledger().End(id);
  Closings().erase(id);
}

void Start(base::WeakPtr<tabs::TabInterface> page, SplitClose how, bool from_menu = false);
void PostStart(tabs::TabInterface* page, SplitClose how, bool from_menu) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                              base::BindOnce(&Start, page->GetWeakPtr(), how, from_menu));
}

// A page that closes itself takes its split view apart, and the others of three
// or four make a new one (crescent::KeepSplitAfterClose): their archive goes
// on. `row` are the pages the dropped archive knew of.
void ArchiveTheRest(const std::vector<base::WeakPtr<tabs::TabInterface>>& row) {
  std::vector<tabs::TabInterface*> rest;
  for (const auto& page : row)
    if (page) rest.push_back(page.get());
  if (rest.size() == row.size() || rest.size() < 2) return;
  const std::vector<tabs::TabInterface*> pages = PagesOf(rest.front());
  if (pages.size() != rest.size() ||
      !std::ranges::all_of(rest, [&](auto* page) { return std::ranges::contains(pages, page); }))
    return;
  Start(rest.front()->GetWeakPtr(), SplitClose::kArchive);
}
// For a close whose split view is no more as it was. Posted: the tab strip may
// still be changing, and the new split view comes before this runs.
void ArchiveTheRestSoon(const Closing& closing) {
  if (closing.how == SplitClose::kArchive)
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                                base::BindOnce(&ArchiveTheRest, closing.row));
}
// A close whose split view, or the page it asks, is no more there: it is off.
void Drop(CloseId id) {
  Closing* closing = Find(id);
  if (!closing) return;
  ArchiveTheRestSoon(*closing);
  CallOff(id);
}

void Finish(CloseId id);
void PostFinish(CloseId id) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Finish, id));
}

// Watches a page that owes a close something, in case it can never come.
class OwingPage : public content::WebContentsObserver {
 public:
  explicit OwingPage(content::WebContents* contents)
      : content::WebContentsObserver(contents), page_(Key(contents)) {}
  // The close waiting for the old document's answer is off. (The answer may
  // still come, and is held.)
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted() && !navigation->IsSameDocument())
      if (const CloseId lost = Ledger().Replaced(page_, base::TimeTicks::Now())) CallOff(lost);
  }
  void WebContentsDestroyed() override {
    const SplitCloseLedger::Gone gone = Ledger().Destroyed(page_);
    if (gone.lost) Drop(gone.lost);
    if (gone.done) PostFinish(gone.done);
  }

 private:
  const SplitCloseLedger::Page page_;
};
std::map<SplitCloseLedger::Page, std::unique_ptr<OwingPage>>& OwingPages() {
  static base::NoDestructor<std::map<SplitCloseLedger::Page, std::unique_ptr<OwingPage>>> pages;
  return *pages;
}
void Watch(content::WebContents* contents) {
  std::unique_ptr<OwingPage>& watch = OwingPages()[Key(contents)];
  if (!watch || watch->web_contents() != contents) watch = std::make_unique<OwingPage>(contents);
}

// The pages of a split view that is still in its window, else empty.
std::vector<tabs::TabInterface*> StillThere(const Closing& closing) {
  TabStripModel* model = closing.window ? closing.window->GetTabStripModel() : nullptr;
  if (!model || model->closing_all() || !model->ContainsSplit(closing.split)) return {};
  return model->GetSplitData(closing.split)->ListTabs();
}

// Whether a close can provably never finish: its window is closing or gone, its
// split view is not in that window any more, or the page it asks is no longer
// there to answer. (A page that shows another document, or is destroyed, ends
// its close at once; a lost report ends at the deadline.) One whose pages are
// leaving is finished by Finish whatever its window does meanwhile.
bool Lost(CloseId id) {
  Closing* closing = Find(id);
  if (!closing || WindowClosing(closing->window.get()) || StillThere(*closing).empty()) return true;
  const SplitCloseLedger::Page asked = Ledger().Asked(id);
  if (!asked) return false;
  content::WebContents* contents = closing->pages[asked].get();
  return !contents || closing->window->GetTabStripModel()->GetIndexOfWebContents(contents) == TabStripModel::kNoTab;
}

// Forgets closes that can never finish and pages that owe nothing any more.
void Sweep() {
  std::vector<CloseId> lost;
  for (const auto& [id, closing] : Closings())
    if (!closing.leaving && Lost(id)) lost.push_back(id);
  for (const CloseId id : lost) Drop(id);
  Ledger().Expire(base::TimeTicks::Now());
  std::erase_if(OwingPages(), [](const auto& watch) {
    return !watch.second->web_contents() || !Ledger().Tracks(watch.first);
  });
}

// A pinned split view's pages unload, but for those that stay loaded, and it stays pinned.
void Unload(BrowserWindowInterface* window, split_tabs::SplitTabId split,
            const std::vector<tabs::TabInterface*>& pages,
            const std::vector<base::WeakPtr<content::WebContents>>& staying) {
  TabStripModel* model = window->GetTabStripModel();
  std::vector<base::WeakPtr<tabs::TabInterface>> row, unloading;
  for (tabs::TabInterface* page : pages) {
    row.push_back(page->GetWeakPtr());
    if (std::ranges::none_of(staying, [&](const auto& kept) { return kept.get() == page->GetContents(); }))
      unloading.push_back(page->GetWeakPtr());
    else if (!IsStashed(page->GetContents()))
      SetLeftOpen(page->GetContents(), true);  // no choice for the next close, as a single pin that is left
  }
  // A visible page would load again at once: the window leaves the split view
  // first, as it leaves a single pin it unloads.
  if (const tabs::TabInterface* front = model->GetActiveTab(); front && front->GetSplit() == split) {
    int next = TabStripModel::kNoTab;
    for (int i = 0; i < model->count() && next == TabStripModel::kNoTab; ++i) {
      tabs::TabInterface* tab = model->GetTabAtIndex(i);
      if (tab->GetSplit() != split && CanSelectAfterTabClose(window, tab)) next = i;
    }
    if (next == TabStripModel::kNoTab)
      ShowBlankAfterTabClose(window);
    else
      model->ActivateTabAt(next);
  }
  for (const auto& page : unloading) {
    if (!page || model->GetIndexOfTab(page.get()) == TabStripModel::kNoTab || IsStashed(page->GetContents()))
      continue;
    auto* lifecycle = resource_coordinator::TabLifecycleUnitExternal::FromWebContents(page->GetContents());
    if (!lifecycle) continue;
    SetStashed(page->GetContents(), true);
    // Memory Saver or an extension may have unloaded the page already.
    if (lifecycle->GetTabState() != mojom::LifecycleUnitState::DISCARDED &&
        !lifecycle->DiscardTab(mojom::LifecycleUnitDiscardReason::EXTERNAL))
      SetStashed(page->GetContents(), false);
  }
  for (const auto& page : row) {
    if (!page || model->GetIndexOfTab(page.get()) == TabStripModel::kNoTab) continue;
    model->NotifyTabChanged(page.get(), TabChangeType::kAll);
    // Discard replaces WebContents: the title is read from the one kept.
    page->GetContents()->NotifyNavigationStateChanged(content::INVALIDATE_TYPE_TITLE);
  }
}

// The split view goes to the Archive as one; a pinned one leaves the pins first.
void Archive(BrowserWindowInterface* window, split_tabs::SplitTabId split,
             const std::vector<tabs::TabInterface*>& pages) {
  TabStripModel* model = window->GetTabStripModel();
  Profile* profile = window->GetProfile();
  std::vector<base::WeakPtr<tabs::TabInterface>> row;
  for (tabs::TabInterface* page : pages) row.push_back(page->GetWeakPtr());
  // The pin address below is for the record made here, which reads it now
  // (CreateHistoricalSplit): whether or not the pages close, none keeps it for a
  // later one.
  const base::ScopedClosureRunner forget_addresses(base::BindOnce(
      [](const std::vector<base::WeakPtr<tabs::TabInterface>>& pages) {
        for (const auto& page : pages)
          if (page) ForgetArchiveAddress(page->GetContents());
      },
      row));
  if (pages.front()->IsPinned()) {
    // Each page is recorded at its pin's saved address, which also waits with
    // it (as when it is unpinned), so that pinning it again brings the pin back.
    for (tabs::TabInterface* page : pages) ArchiveAtSavedURL(page->GetContents());
    // Removes the pins: other windows' copies and phone sync follow.
    model->UnpinSplit(split);
    for (const auto& page : row)
      if (page && !page->IsPinned()) ForgetRetainedPin(profile, TabArchiveIdentity(page->GetContents()), removals::Why::kPersonDeleted);
  }
  const auto here = [&] {
    std::vector<tabs::TabInterface*> tabs;
    for (const auto& page : row)
      if (page && model->GetIndexOfTab(page.get()) != TabStripModel::kNoTab) tabs.push_back(page.get());
    return tabs;
  };
  std::vector<tabs::TabInterface*> leaving = here();
  if (leaving.empty() || !model->ContainsSplit(split)) return;
  // A page whose report is still out must not keep this close from closing it.
  for (tabs::TabInterface* page : leaving) SplitCloseLetsGo(page->GetContents());
  const std::optional<tab_groups::TabGroupId> group = leaving.front()->GetGroup();
  switch (SplitArchiveRouteFor(group ? model->group_model()->GetTabGroup(*group)->tab_count() : 0,
                               leaving.size())) {
    case SplitArchiveRoute::kCloseWholeGroup:
      // As Chromium closes a group it keeps saved: that makes the one entry.
      model->delegate()->OnGroupsDestruction({*group}, base::DoNothing(), /*delete_groups=*/false);
      return;
    case SplitArchiveRoute::kLeaveGroup: {
      std::vector<int> indices;
      for (tabs::TabInterface* page : leaving) indices.push_back(model->GetIndexOfTab(page));
      model->RemoveFromGroup(indices);
      leaving = here();
      if (leaving.empty() || !model->ContainsSplit(split)) return;
      break;
    }
    case SplitArchiveRoute::kEntry:
      break;
  }
  // The pages make one entry as they close (a private window keeps none).
  if (!profile->IsOffTheRecord()) {
    if (auto* service = TabRestoreServiceFactory::GetForProfile(profile))
      service->CreateHistoricalSplit(BrowserLiveTabContext::From(window), split);
  }
  model->CloseTabsAsOne(leaving);
}

// Every page that asked has agreed and run its unload handlers, or the
// deadline for their reports has passed.
void Finish(CloseId id) {
  Closing* waiting = Find(id);
  if (!waiting) return;
  // The window's own close is under way. These pages have run their unload
  // handlers: should that close be called off, this one finishes then.
  if (waiting->window && WindowClosing(waiting->window.get())) {
    if (!waiting->deadline) waiting->deadline = std::make_unique<base::OneShotTimer>();
    waiting->deadline->Start(FROM_HERE, kSplitCloseRetry, base::BindOnce(&PostFinish, id));
    return;
  }
  auto found = Closings().extract(id);
  const Closing closing = std::move(found.mapped());
  Ledger().End(id);
  if (!closing.window) return;
  const std::vector<tabs::TabInterface*> pages = StillThere(closing);
  if (pages.empty()) {
    ArchiveTheRestSoon(closing);
    return;
  }
  // A page that joined while the others ran their unload handlers has not been
  // asked: the split view's close begins again.
  if (!std::ranges::all_of(pages, [&](auto* page) { return Holds(closing, page); })) {
    PostStart(pages.front(), closing.how, closing.from_menu);
    return;
  }
  if (closing.how == SplitClose::kUnload) {
    if (pages.front()->IsPinned()) Unload(closing.window.get(), closing.split, pages, closing.staying);
  } else {
    Archive(closing.window.get(), closing.split, pages);
  }
}

// Every page has agreed: those with unload handlers run them, as a single tab
// closing does, and the split view closes when the last has.
void Leave(CloseId id) {
  Closing* closing = Find(id);
  if (!closing) return;
  std::vector<SplitCloseLedger::Page> keys;
  std::vector<base::WeakPtr<content::WebContents>> run;
  for (const SplitCloseLedger::Page page : Ledger().Agreed(id)) {
    content::WebContents* contents = closing->pages[page].get();
    if (!contents || !contents->NeedToFireBeforeUnloadOrUnloadEvents()) continue;
    keys.push_back(page);
    run.push_back(contents->GetWeakPtr());
  }
  Ledger().Tell(id, keys, base::TimeTicks::Now());
  closing->leaving = true;
  if (run.empty()) {
    PostFinish(id);
    return;
  }
  // A report that is lost must not leave the split view half closed.
  closing->deadline = std::make_unique<base::OneShotTimer>();
  closing->deadline->Start(FROM_HERE, kSplitCloseDeadline, base::BindOnce(&PostFinish, id));
  for (const auto& contents : run) {
    // A page may report its close at once.
    if (!contents) continue;
    Watch(contents.get());
    contents->ClosePage();
  }
}

// Asks the next page that wants to be asked; with none left, they go.
void AskNext(CloseId id) {
  Closing* closing = Find(id);
  if (!closing) return;
  if (WindowClosing(closing->window.get())) {
    CallOff(id);
    return;
  }
  if (StillThere(*closing).empty()) {
    Drop(id);
    return;
  }
  TabStripModel* model = closing->window->GetTabStripModel();
  for (;;) {
    const SplitCloseLedger::Page page = Ledger().Peek(id);
    if (!page) {
      // A page that joined the split view meanwhile is asked too.
      bool joined = false;
      for (tabs::TabInterface* member : StillThere(*closing))
        if (!Holds(*closing, member)) joined |= Join(id, *closing, member);
      if (joined) continue;
      break;
    }
    // One question to a page at a time (SplitCloseLedger::OldAnswerDue).
    if (Ledger().OldAnswerDue(page, base::TimeTicks::Now())) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&AskNext, id), kSplitCloseRetry);
      return;
    }
    Ledger().Next(id);
    const base::WeakPtr<content::WebContents> contents = closing->pages[page];
    if (!contents || model->GetIndexOfWebContents(contents.get()) == TabStripModel::kNoTab ||
        !contents->NeedToFireBeforeUnloadOrUnloadEvents())
      continue;
    Ledger().Asking(id, page);
    Watch(contents.get());
    if (closing->by_rule) AskInSilence(contents.get());
    // Chromium's own question; its answer comes to SplitCloseHeardBeforeUnload.
    if (model->delegate()->RunUnloadListenerBeforeClosing(contents.get())) return;
    if (contents) UnloadAskedDone(contents.get());
    closing = Find(id);
    if (!closing) return;
    Ledger().Unasked(id, page);
  }
  Leave(id);
}

void Start(base::WeakPtr<tabs::TabInterface> page, SplitClose how, bool from_menu) {
  const std::vector<tabs::TabInterface*> pages = PagesOf(page.get());
  if (pages.empty() || (how == SplitClose::kUnload && !page->IsPinned())) return;
  BrowserWindowInterface* window = page->GetBrowserWindowInterface();
  if (WindowClosing(window)) return;
  // Closes that can never finish give way; while one is under way, another
  // request for its split view does nothing (a second Cmd+W, a held key, a
  // second press): what its pages were asked and told stands.
  Sweep();
  const std::string split = page->GetSplit()->ToString();
  if (Ledger().Under(split)) return;
  const CloseId id = Ledger().Begin(split, {});
  Closing& closing = Closings()
                         .emplace(id, Closing{window->GetWeakPtr(), *page->GetSplit(), how})
                         .first->second;
  const tabs::TabInterface* front = window->GetTabStripModel()->GetActiveTab();
  closing.from_menu = from_menu;
  closing.by_rule = how == SplitClose::kUnload && !from_menu && front && std::ranges::contains(pages, front);
  for (tabs::TabInterface* member : pages) Join(id, closing, member);
  AskNext(id);
}

// What `page`'s split view row is; nullopt when it is in none.
std::optional<SplitRowFacts> FactsOf(tabs::TabInterface* page) {
  const std::vector<tabs::TabInterface*> pages = PagesOf(page);
  if (pages.empty()) return std::nullopt;
  SplitRowFacts facts;
  TabStripModel* model = page->GetBrowserWindowInterface()->GetTabStripModel();
  facts.pinned = page->IsPinned();
  for (tabs::TabInterface* member : pages) {
    content::WebContents* contents = member->GetContents();
    facts.shown |= model->IsTabInForeground(model->GetIndexOfTab(member));
    facts.open |= SplitPageKeepsRowOpen(!SavedURL(contents).is_empty(), IsKeptLoaded(contents), IsStashed(contents));
  }
  facts.open |= facts.shown;
  if (facts.pinned && !facts.open)
    facts.open_elsewhere = std::ranges::any_of(
        pages, [](auto* member) { return PinOpenElsewhere(member) || PinShownElsewhere(member); });
  return facts;
}

CloseClicks& Clicks() {
  static CloseClicks clicks;
  return clicks;
}
// Where the pointer was when a split view close was last asked, until it moves
// off that spot (PointerLeaving) or off a row's button.
std::optional<gfx::Point>& CloseAskedAt() {
  static std::optional<gfx::Point> point;
  return point;
}
bool PointerWithin(int distance) {
  const std::optional<gfx::Point>& asked = CloseAskedAt();
  if (!asked) return false;
  const gfx::Vector2d moved = display::Screen::Get()->GetCursorScreenPoint() - *asked;
  return std::abs(moved.x()) <= distance && std::abs(moved.y()) <= distance;
}

// Forgets where a close was asked as soon as the pointer is a button's width
// from there: rows come and go, so no one button can tell.
class PointerLeaving : public ui::EventObserver {
 public:
  void Watch(gfx::NativeWindow window) {
    if (!monitor_)
      monitor_ = views::EventMonitor::CreateApplicationMonitor(
          this, window, {ui::EventType::kMouseMoved, ui::EventType::kMouseDragged});
  }
  void OnEvent(const ui::Event& event) override {
    if (PointerWithin(kRowButtonSize)) return;
    CloseAskedAt().reset();
    monitor_.reset();
  }

 private:
  std::unique_ptr<views::EventMonitor> monitor_;
};
PointerLeaving& Leaving() {
  static base::NoDestructor<PointerLeaving> leaving;
  return *leaving;
}

// A split view row's "−" or "×".
class SplitRowButtonView : public views::ImageButton {
  METADATA_HEADER(SplitRowButtonView, views::ImageButton)

 public:
  SplitRowButtonView(base::RepeatingCallback<tabs::TabInterface*()> page, base::RepeatingClosure put_away)
      : views::ImageButton(base::BindRepeating(&SplitRowButtonView::Pressed, base::Unretained(this))),
        page_(std::move(page)),
        put_away_(std::move(put_away)) {
    SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
    SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
    SetPreferredSize(gfx::Size(kRowButtonSize, kRowButtonSize));
    // As a tab's own close button: the mouse and assistive technology.
    SetFocusBehavior(FocusBehavior::ACCESSIBLE_ONLY);
    SetHasInkDropActionOnClick(true);
    views::InkDrop::Get(this)->SetMode(views::InkDropHost::InkDropMode::ON);
    views::InkDrop::Get(this)->SetBaseColor(color_);
    views::InstallCircleHighlightPathGenerator(this);
    GetViewAccessibility().SetName(std::u16string(u"Close This Item"));
    SetVisible(false);
    SetShortcutTooltip(this, base::BindRepeating(&SplitRowButtonView::Tip, base::Unretained(this)));
  }

  // The pointer came from a page of the row: its hover card goes.
  void OnMouseEntered(const ui::MouseEvent& event) override {
    put_away_.Run();
    wait_.Entered(!(event.flags() & ui::EF_IS_SYNTHESIZED), PointerWithin(kRowButtonSize));
    views::ImageButton::OnMouseEntered(event);
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    wait_.Left();
    // The pointer moved off, rather than the button from under it.
    if (!(event.flags() & ui::EF_IS_SYNTHESIZED)) CloseAskedAt().reset();
    views::ImageButton::OnMouseExited(event);
  }
  // Pressed by name, by assistive technology: there is no pointer to guard
  // against (the default action would otherwise arrive as a mouse press).
  bool HandleAccessibleAction(const ui::AXActionData& data) override {
    if (data.action != ax::mojom::Action::kDoDefault) return views::ImageButton::HandleAccessibleAction(data);
    Act();
    return true;
  }

  bool Update(bool hovered_or_focused, bool collapsed) {
    tabs::TabInterface* page = page_.Run();
    const std::optional<SplitRowFacts> facts = FactsOf(page);
    const SplitRowButton button = facts ? SplitRowButtonFor(*facts) : SplitRowButton::kNone;
    const bool drawn = facts && SplitRowButtonDrawn(button, facts->shown, hovered_or_focused, collapsed);
    // Hidden buttons have no pointer on them, whatever their old bounds say.
    wait_.Became(does_, button,
                 GetVisible() && GetBoundsInScreen().Contains(display::Screen::Get()->GetCursorScreenPoint()));
    does_ = button;
    if (button != SplitRowButton::kNone) {
      const bool off_the_record = page->GetBrowserWindowInterface()->GetProfile()->IsOffTheRecord();
      const std::u16string name = SplitRowButtonName(button, off_the_record);
      const bool changed = name != GetViewAccessibility().GetCachedName() || facts->shown != shown_;
      shown_ = facts->shown;
      GetViewAccessibility().SetName(name);
      SetTooltipText(name);
      if (button != button_) {
        button_ = button;
        SetIcon();
      }
      if (changed) RefreshShortcutTooltip(this);
    }
    window_shows_ = facts && facts->shown;
    pinned_ = facts && facts->pinned;
    SetVisible(drawn);
    return drawn;
  }

  SplitRowButtonState state() const { return {.button = does_, .pinned = pinned_, .shown = window_shows_}; }
  void SetColor(ui::ColorId color) {
    if (color == color_) return;
    color_ = color;
    views::InkDrop::Get(this)->SetBaseColor(color_);
    if (button_ != SplitRowButton::kNone) SetIcon();
  }

 private:
  void SetIcon() {
    SetImageModel(STATE_NORMAL, ui::ImageModel::FromVectorIcon(
                                    button_ == SplitRowButton::kClose ? kRemoveIcon : vector_icons::kCloseIcon,
                                    color_, kRowIconSize));
  }

  // The bubble; a screen reader also hears which pages the button acts on.
  std::optional<ShortcutTip> Tip() const {
    tabs::TabInterface* page = page_.Run();
    const std::optional<SplitRowFacts> facts = FactsOf(page);
    const SplitRowButton button = facts ? SplitRowButtonFor(*facts) : SplitRowButton::kNone;
    if (button == SplitRowButton::kNone) return std::nullopt;
    BrowserWindowInterface* window = page->GetBrowserWindowInterface();
    ShortcutTip tip{.name = SplitRowButtonName(button, window->GetProfile()->IsOffTheRecord()),
                    .before_show = put_away_};
    if (SplitRowButtonNamesCloseKey(button, facts->shown)) tip.shortcut = CurrentShortcut(window, IDC_CLOSE_TAB);
    for (tabs::TabInterface* member : PagesOf(page)) {
      const std::u16string title = ShownTitle(member->GetContents());
      tip.help += (tip.help.empty() ? u"" : u", ") + title;
    }
    return tip;
  }

  void Pressed(const ui::Event& event) {
    if (!SidebarCloseClickActs(event, /*split=*/true)) return;
    const std::optional<SplitRowFacts> facts = FactsOf(page_.Run());
    if (event.IsMouseEvent() && facts &&
        !wait_.Acts(SplitRowButtonFor(*facts), PointerWithin(kPointerRestSlop)))
      return;
    Act();
  }

  void Act() {
    tabs::TabInterface* page = page_.Run();
    const std::optional<SplitRowFacts> facts = FactsOf(page);
    switch (facts ? SplitRowButtonFor(*facts) : SplitRowButton::kNone) {
      case SplitRowButton::kClose:
        CloseSplitView(page, SplitClose::kUnload);
        break;
      case SplitRowButton::kArchive:
        CloseSplitView(page, SplitClose::kArchive);
        break;
      case SplitRowButton::kNone:
        break;
    }
  }

  const base::RepeatingCallback<tabs::TabInterface*()> page_;
  const base::RepeatingClosure put_away_;
  SplitRowButton button_ = SplitRowButton::kNone;  // what the icon shows
  SplitRowButton does_ = SplitRowButton::kNone;     // at the last update
  ArchiveWait wait_;
  bool shown_ = false;
  bool window_shows_ = false;  // at the last update, with a button or without
  bool pinned_ = false;
  ui::ColorId color_ = kColorTabForegroundInactiveFrameActive;
};

BEGIN_METADATA(SplitRowButtonView)
END_METADATA

}  // namespace

void CloseSplitView(tabs::TabInterface* page, SplitClose how) {
  if (!page) return;
  // The "×" that comes to this pointer waits for it to leave.
  if (BrowserWindowInterface* window = page->GetBrowserWindowInterface(); window && window->GetWindow()) {
    CloseAskedAt() = display::Screen::Get()->GetCursorScreenPoint();
    Leaving().Watch(window->GetWindow()->GetNativeWindow());
  }
  // After the click, key or menu that asked: closing changes the tab strip.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                              base::BindOnce(&Start, page->GetWeakPtr(), how, ScopedCloseFromMenu::On()));
}

bool CloseSplitRowOfPage(tabs::TabInterface* page) {
  const std::optional<SplitRowFacts> facts = FactsOf(page);
  if (!facts || !SplitCloseButtonArchives(facts->pinned, facts->shown)) return false;
  CloseSplitView(page, SplitClose::kArchive);
  return true;
}

bool ArchiveSplitRowOfPage(tabs::TabInterface* page) {
  const std::optional<SplitRowFacts> facts = FactsOf(page);
  if (!facts || !SplitMiddleClickArchives(facts->pinned)) return false;
  CloseSplitView(page, SplitClose::kArchive);
  return true;
}

std::vector<tabs::TabHandle> TakeSplitViewsFromClose(BrowserWindowInterface* window,
                                                     const std::vector<tabs::TabHandle>& tabs) {
  TabStripModel* model = window ? window->GetTabStripModel() : nullptr;
  if (!model) return tabs;
  std::vector<split_tabs::SplitTabId> splits;  // ClosingTab::split is a place here, from 1
  std::vector<tabs::TabInterface*> first_pages;
  std::vector<ClosingTab> closing;
  std::vector<tabs::TabHandle> asked;
  for (const tabs::TabHandle handle : tabs) {
    tabs::TabInterface* tab = handle.Get();
    // A page of a split view that is closing as one right now is left to it.
    if (SplitCloseUnderWay(tab)) continue;
    asked.push_back(handle);
    ClosingTab one;
    if (tab && tab->IsSplit() && model->GetIndexOfTab(tab) != TabStripModel::kNoTab) {
      const split_tabs::SplitTabId split = *tab->GetSplit();
      auto found = std::ranges::find(splits, split);
      if (found == splits.end()) {
        splits.push_back(split);
        first_pages.push_back(tab);
        found = std::prev(splits.end());
      }
      one = {.split = static_cast<int>(found - splits.begin()) + 1,
             .pinned = tab->IsPinned(),
             .split_size = static_cast<int>(model->GetSplitData(split)->ListTabs().size())};
    }
    closing.push_back(one);
  }
  const ClosingPlan plan = PlanClosingTabs(closing);
  for (const int split : plan.unload) CloseSplitView(first_pages[split - 1], SplitClose::kUnload);
  if (plan.archive) CloseSplitView(first_pages[plan.archive - 1], SplitClose::kArchive);
  std::vector<tabs::TabHandle> rest;
  for (const size_t at : plan.close) {
    if (tabs::TabInterface* tab = asked[at].Get()) SplitCloseLetsGo(tab->GetContents());
    rest.push_back(asked[at]);
  }
  return rest;
}

bool SplitCloseTakesOwnClose(content::WebContents* contents) {
  auto* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  if (!tab || PageCloseFor(tab->IsPinned(), tab->IsSplit(), !SavedURL(contents).is_empty()) !=
                  PageClose::kUnloadSplit)
    return false;
  CloseSplitView(tab, SplitClose::kUnload);
  return true;
}

bool SplitCloseUnderWay(tabs::TabInterface* tab) {
  if (!tab || !tab->IsSplit()) return false;
  const CloseId id = Ledger().Under(tab->GetSplit()->ToString());
  return id && !Lost(id);
}

void SplitCloseLetsGo(content::WebContents* contents) {
  // A close that waited for this page's answer will not get it.
  if (const CloseId orphaned = Ledger().Forget(Key(contents))) CallOff(orphaned);
}

bool SplitCloseHeardBeforeUnload(content::WebContents* contents, bool proceed, bool window_waits) {
  const SplitCloseLedger::Answer answer = Ledger().Answered(Key(contents), proceed);
  if (!answer.owed) return false;
  const bool in_silence = AskedInSilence(contents);
  UnloadAskedDone(contents);
  if (in_silence && !proceed) NoteWouldAsk(contents);
  Closing* closing = answer.close ? Find(answer.close) : nullptr;
  // Asked in silence, a page that would have shown its question stays loaded, and the others go on closing.
  if (in_silence && !proceed && !window_waits && closing && !WindowClosing(closing->window.get())) {
    closing->pages.erase(Key(contents));
    closing->staying.push_back(contents->GetWeakPtr());
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&AskNext, answer.close));
    return false;  // (Chromium notes that the page stays)
  }
  if (proceed && !window_waits && closing && !WindowClosing(closing->window.get())) {
    // Out of the page's own callback before the next question.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&AskNext, answer.close));
    return true;
  }
  // The page stays, or the window is closing: the close that asked is off.
  if (answer.close) CallOff(answer.close);
  // A page that stays, and an answer the window's own close waits for, are
  // Chromium's to handle.
  if (!proceed || window_waits) return false;
  // The page agreed to be left, but no close is there to take it: it stays.
  performance_manager::priority::SetPageIsClosing(contents, /*is_closing=*/false);
  return true;
}

bool SplitCloseHeldContents(content::WebContents* contents) {
  const SplitCloseLedger::Report report = Ledger().Closed(Key(contents), base::TimeTicks::Now());
  if (report.done) PostFinish(report.done);
  return report.held;
}

bool SidebarCloseClickActs(const ui::Event& event, bool split) {
  if (!event.IsMouseEvent()) return true;
  return Clicks().Acts(event.AsMouseEvent()->GetClickCount(), split);
}

std::unique_ptr<views::View> CreateSplitRowButton(base::RepeatingCallback<tabs::TabInterface*()> page,
                                                  base::RepeatingClosure put_away) {
  return std::make_unique<SplitRowButtonView>(std::move(page), std::move(put_away));
}

bool UpdateSplitRowButton(views::View* button, bool hovered_or_focused, bool collapsed) {
  auto* row_button = views::AsViewClass<SplitRowButtonView>(button);
  return row_button && row_button->Update(hovered_or_focused, collapsed);
}

SplitRowButtonState StateOfSplitRowButton(const views::View* button) {
  const auto* row_button = views::AsViewClass<SplitRowButtonView>(button);
  return row_button ? row_button->state() : SplitRowButtonState();
}

void SetSplitRowButtonColor(views::View* button, ui::ColorId color) {
  if (auto* row_button = views::AsViewClass<SplitRowButtonView>(button)) row_button->SetColor(color);
}

PinRowButton PinRowButtonOf(tabs::TabInterface* tab, bool fresh) {
  if (!tab || !tab->IsPinned() || tab->IsSplit()) return PinRowButton::kNone;
  content::WebContents* contents = tab->GetContents();
  if (!contents || IsFavorite(contents)) return PinRowButton::kNone;
  PinRowFacts facts{.pinned = true, .no_saved_url = SavedURL(contents).is_empty()};
  // The same inputs as the dimming of unloaded rows: also a pin restored and still waiting.
  facts.unloaded = TabIsUnloaded(false, false, IsPinUnloaded(tab), IsStashed(contents), contents->WasDiscarded(),
                                 contents->GetController().NeedsReload());
  // Only an unloaded copy can be removed, so only it asks whether another window has the page: a loaded one never does.
  // Drawing a row uses what is cheap (the index of loaded pins, a window's pins in front); a press looks at every
  // window's tab strip as it is now.
  if (facts.unloaded)
    facts.open_elsewhere = fresh ? PinLoadedElsewhere(tab) || PinShownElsewhere(tab)
                                 : PinLoadedElsewhereCached(tab) || PinShownElsewhere(tab);
  return PinRowButtonFor(facts);
}

namespace {
void RemovePinNow(base::WeakPtr<tabs::TabInterface> row) {
  // Looked at again: a moment has passed since the press.
  if (!row || PinRowButtonOf(row.get(), /*fresh=*/true) != PinRowButton::kRemove) return;
  BrowserWindowInterface* window = row->GetBrowserWindowInterface();
  TabStripModel* model = window ? window->GetTabStripModel() : nullptr;
  const int index = model ? model->GetIndexOfTab(row.get()) : TabStripModel::kNoTab;
  if (index == TabStripModel::kNoTab) return;
  // As a Space's delete archives its pins (crescent/archive_views.cc): the pin is recorded at its saved address,
  // which waits with it, so that pinning it again brings the pin back; it is no pin any more (other windows' copies
  // and phone sync follow); and the page then closes into the Archive (a private window keeps none).
  const base::WeakPtr<content::WebContents> contents = row->GetContents()->GetWeakPtr();
  const std::string identity = TabArchiveIdentity(row->GetContents());
  ArchiveAtSavedURL(row->GetContents());
  const base::ScopedClosureRunner forget_address(base::BindOnce(
      [](const base::WeakPtr<content::WebContents>& page) {
        if (page) ForgetArchiveAddress(page.get());
      },
      contents));
  model->SetTabPinned(index, false);
  if (!row) return;
  if (!row->IsPinned()) ForgetRetainedPin(window->GetProfile(), identity, removals::Why::kPersonDeleted);
  if (model->GetIndexOfTab(row.get()) != TabStripModel::kNoTab)
    model->CloseTab(row->GetHandle(), TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
}
}  // namespace

bool RemovePinFromRow(tabs::TabInterface* tab) {
  if (PinRowButtonOf(tab, /*fresh=*/true) != PinRowButton::kRemove) return false;
  // After the click: the pin leaves the row that was pressed.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                              base::BindOnce(&RemovePinNow, tab->GetWeakPtr()));
  return true;
}

namespace {
void UnloadPinNow(base::WeakPtr<tabs::TabInterface> row) {
  if (!row || PinRowButtonOf(row.get(), /*fresh=*/true) != PinRowButton::kUnload) return;
  BrowserWindowInterface* window = row->GetBrowserWindowInterface();
  if (!window || window->GetTabStripModel()->GetIndexOfTab(row.get()) == TabStripModel::kNoTab) return;
  // As the Close Tab key when the pin is in front, else as Close in its menu (HowPinCloses): the pin stays (TabStripModel::CloseWebContents).
  window->GetTabStripModel()->CloseWebContents(
      row->GetContents(), TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
}
}  // namespace

bool PressPinRowButton(tabs::TabInterface* tab, const ui::Event& event, std::optional<PinRowButton> drawn) {
  // What the row showed, and what is so now: a button that was drawn and whose action has gone (another window has the
  // page now) takes the press and does nothing, rather than leaving it to Chromium's close, which could stash a copy.
  // The row's own record of what it drew is used when there is one: worked out again now, it could already be none.
  const PinRowButton shown = drawn ? *drawn : PinRowButtonOf(tab);
  if (shown == PinRowButton::kNone) return false;
  const PinRowButton kind = PinRowButtonOf(tab, /*fresh=*/true);
  // Only the action the row showed is done: if it has changed since ("−" drawn, the page unloaded since, so "×" now),
  // the press does nothing and the row shows the new button.
  if (kind != shown) return true;
  // A later click of a double click does nothing (crescent/split_row.h PinRowPressActs), though it is the button's.
  // (A touch tap counts its taps as a click counts its clicks.)
  const bool by_pointer = event.IsMouseEvent() || event.IsGestureEvent();
  const int clicks = event.IsMouseEvent()     ? event.AsMouseEvent()->GetClickCount()
                     : event.IsGestureEvent() ? event.AsGestureEvent()->details().tap_count()
                                              : 0;
  if (!PinRowPressActs(by_pointer, clicks)) return true;
  switch (kind) {
    case PinRowButton::kUnload:
      // After the click: the page unloads under the row that was pressed.
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                                  base::BindOnce(&UnloadPinNow, tab->GetWeakPtr()));
      return true;
    case PinRowButton::kRemove:
      return RemovePinFromRow(tab);
    case PinRowButton::kNone:
      break;
  }
  return false;
}

void SetPinRowButtonIcon(views::View* button, PinRowButton kind, SkColor color) {
  if (!button || kind == PinRowButton::kNone) return;
  const ui::ImageModel icon = ui::ImageModel::FromVectorIcon(
      kind == PinRowButton::kUnload ? kRemoveIcon : vector_icons::kCloseIcon, color, kRowIconSize);
  // The tab's own close button is an image button; its type is not this file's to know.
  for (const views::Button::ButtonState state :
       {views::Button::STATE_NORMAL, views::Button::STATE_HOVERED, views::Button::STATE_PRESSED}) {
    if (auto* image = views::AsViewClass<views::ImageButton>(button))
      image->SetImageModel(state, icon);
    else if (auto* label = views::AsViewClass<views::LabelButton>(button))
      label->SetImageModel(state, icon);
  }
}

}  // namespace crescent
