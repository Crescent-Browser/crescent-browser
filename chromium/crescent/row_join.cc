// Copyright 2026 Crescent Authors. MIT License.
// Dragging a row onto a row joins them in a split view (the rules are in
// crescent/sidebar_row_drop.h). The page that joins takes the row's section
// and folder. Nothing a pin holds is given up: pins that join keep their
// identity, saved address, name and emoji, which a split view only stops
// offering to change (crescent/pin_state.h), and a pin that joins a row in
// Today keeps its saved address with its tab, as any unpinned pin does, until it
// is pinned again; its name and emoji are the page's own and go with it.
#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "base/check.h"
#include "base/check_op.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "crescent/sidebar_row_drop.h"
#include "crescent/split_layout.h"
#include "crescent/split_widths.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"

namespace crescent {
namespace {

// The pages of the row `tab` is in: the tab, or its split view's pages.
std::vector<tabs::TabInterface*> RowPages(TabStripModel* model, tabs::TabInterface* tab) {
  if (const auto split = tab->GetSplit()) return model->GetSplitData(*split)->ListTabs();
  return {tab};
}

// Whether `tab` is of the Space a row is joined in: `space`, a card's of the Spaces page, or the one the window shows ("").
bool IsOfSpace(BrowserWindowInterface* browser, tabs::TabInterface* tab, const std::string& space) {
  return space.empty() ? IsTabInActiveSpace(browser, tab) : SpaceForTab(browser, tab) == space;
}

// `dragged`: the page is the one being dragged. A snoozed row can be dragged out of the Snoozed section and joined to a row: its drop wakes it
// first (ApplyRowDrop), so a sleeping page is not "closing" as a dragged page, only as a page of the row it would join. A Favorite that is dragged
// leaves the grid as it joins (JoinRow), and onto a card a page comes from any Space of the window: neither keeps it from joining.
JoinPage PageFacts(BrowserWindowInterface* browser, tabs::TabInterface* tab, const std::string& space, bool dragged = false) {
  content::WebContents* contents = tab->GetContents();
  return {.identity = TabArchiveIdentity(contents),
          .favorite = !dragged && IsFavorite(contents),
          .grouped = tab->GetGroup().has_value(),
          .in_space = (dragged && !space.empty()) || IsOfSpace(browser, tab, space),
          // A sleeping pin has no row of its own in the lists, either.
          .closing = IsPinClosing(contents) || (!dragged && IsTabAsleep(tab)),
          .split = tab->IsSplit()};
}

bool IsIn(TabStripModel* model, const tabs::TabInterface* tab) {
  return tab && model->GetIndexOfTab(tab) != TabStripModel::kNoTab;
}

// The dragged pages' facts; none unless they are all in `browser`.
std::vector<JoinPage> DraggedFacts(BrowserWindowInterface* browser,
                                   const std::vector<tabs::TabInterface*>& dragged,
                                   const std::string& space) {
  std::vector<JoinPage> pages;
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      browser->GetTabStripModel()->closing_all())
    return pages;
  for (tabs::TabInterface* tab : dragged) {
    if (!tab || tab->GetBrowserWindowInterface() != browser || !IsIn(browser->GetTabStripModel(), tab)) return {};
    pages.push_back(PageFacts(browser, tab, space, /*dragged=*/true));
  }
  return pages;
}

}  // namespace

bool CanDragJoin(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& dragged) {
  return CanDragJoinRows(DraggedFacts(browser, dragged, std::string()));
}

RowJoin RowJoinFor(const std::vector<tabs::TabInterface*>& dragged, tabs::TabInterface* target, const std::string& space) {
  BrowserWindowInterface* browser = target ? target->GetBrowserWindowInterface() : nullptr;
  const std::vector<JoinPage> pages = DraggedFacts(browser, dragged, space);
  if (pages.empty() || !IsIn(browser->GetTabStripModel(), target)) return RowJoin::kNo;
  std::vector<JoinPage> row;
  for (tabs::TabInterface* tab : RowPages(browser->GetTabStripModel(), target)) row.push_back(PageFacts(browser, tab, space));
  return RowJoinAnswer(pages, row);
}

bool JoinRow(tabs::TabInterface* dragged, tabs::TabInterface* target, tabs::TabInterface* before, const std::string& in_space, bool bring_front) {
  if (RowJoinFor({dragged}, target, in_space) != RowJoin::kYes) return false;
  BrowserWindowInterface* browser = target->GetBrowserWindowInterface();
  TabStripModel* model = browser->GetTabStripModel();
  const bool pinned = target->IsPinned();
  const std::string folder = pinned ? TabFolder(target->GetContents()) : std::string();
  const std::string space = SpaceForTab(browser, target);
  // Model observers run between the steps and may close or move a tab: each
  // step looks at who is still here.
  const base::WeakPtr<BrowserWindowInterface> window = browser->GetWeakPtr();
  const base::WeakPtr<tabs::TabInterface> page = dragged->GetWeakPtr();
  // The row page the new one goes before; none (or one that has left the row) puts it last.
  const base::WeakPtr<tabs::TabInterface> anchor = before ? before->GetWeakPtr() : nullptr;
  std::vector<base::WeakPtr<tabs::TabInterface>> row;
  for (tabs::TabInterface* tab : RowPages(model, target)) row.push_back(tab->GetWeakPtr());
  const auto row_here = [&]() -> std::vector<tabs::TabInterface*> {
    std::vector<tabs::TabInterface*> pages;
    if (!window || !page || page->GetBrowserWindowInterface() != window.get() || !IsIn(model, page.get()))
      return {};
    for (const auto& tab : row) {
      if (!tab || tab->GetBrowserWindowInterface() != window.get() || !IsIn(model, tab.get()) ||
          tab->IsPinned() != pinned)
        return {};
      pages.push_back(tab.get());
    }
    return pages;
  };
  // The dragged pin's row leaves its list: folders placed around it stay put.
  LeaveFolderPlaces(page.get());
  // An unloaded pin opens its saved page first: the split view shows it, and a
  // pin that leaves the pins must not be left on an older page.
  LoadStashed(page->GetContents());
  if (row_here().empty()) return false;
  // A Favorite leaves the grid, to the head of the pins; the steps below take it on from there.
  if (IsFavorite(page->GetContents())) {
    LeaveFavorites(browser, page.get(), space);
    if (row_here().empty()) return false;
  }
  if (page->IsPinned() != pinned) {
    if (pinned) {
      model->SetTabPinned(model->GetIndexOfTab(page.get()), true);
    } else {
      // Its saved address waits with the tab (crescent/pin_state.h KeptPin).
      model->SetTabPinned(model->GetIndexOfTab(page.get()), false);
      if (!page) return false;
    }
  }
  std::vector<tabs::TabInterface*> pages = row_here();
  if (pages.empty() || page->IsPinned() != pinned) return false;
  // The row's Space and folder; a pin that was due is not any more.
  SetTabSpace(page->GetContents(), space);
  if (pinned) SetTabFolder(page->GetContents(), folder);
  for (tabs::TabInterface* tab : pages) SetSnoozeUntil(tab, 0);
  SetSnoozeUntil(page.get(), 0);
  pages = row_here();
  if (pages.empty() || page->IsSplit()) return false;
  // A split view is made in one step: one that takes a page is made again.
  split_tabs::SplitTabVisualData visual(split_tabs::SplitTabLayout::kSideBySide);
  std::vector<double> widths;
  if (const auto split = pages.front()->GetSplit()) {
    visual = *model->GetSplitData(*split)->visual_data();
    pages = model->GetSplitData(*split)->ListTabs();
    // Filled up since RowJoinFor answered: it is left as it is.
    if (pages.size() >= static_cast<size_t>(kMaxSplitPanes)) return false;
    widths = SavedSplitWidths(browser, pages);
    if (widths.empty() && pages.size() == 2) widths = {visual.split_ratio(), 1.0 - visual.split_ratio()};
    model->RemoveSplit(*split);
  }
  visual.set_split_ratio(0.5);
  if (row_here().empty()) return false;
  for (tabs::TabInterface* tab : pages)
    if (tab->IsSplit()) return false;
  // The place: before the anchor page when it is still one of the row's, else after the last page.
  const size_t place = static_cast<size_t>(std::ranges::find(pages, anchor.get()) - pages.begin());
  const int last = model->GetIndexOfTab(pages.back());
  const int from = model->GetIndexOfTab(page.get());
  const std::optional<int> anchor_index =
      place < pages.size() ? std::optional<int>(model->GetIndexOfTab(pages[place])) : std::nullopt;
  model->MoveWebContentsAt(from, JoinMoveIndex(from, anchor_index, last), /*select_after_move=*/false);
  pages = row_here();
  // AddToNewSplit CHECKs its size.
  if (pages.empty() || pages.size() >= static_cast<size_t>(kMaxSplitPanes) || page->IsSplit()) return false;
  // The split's pages in the order they will have: the new one at its place.
  const tabs::TabInterface* const first = pages.front();
  const size_t at = std::min(place, pages.size());
  pages.insert(pages.begin() + static_cast<std::ptrdiff_t>(at), page.get());
  if (!widths.empty() && widths.size() + 1 == pages.size())
    SaveSplitWidths(browser, pages, InsertPane(widths, static_cast<int>(at)));
  // The row's original first page leads (AddToNewSplit sorts the indices, and the split keeps its section and group).
  std::vector<int> indices = {model->GetIndexOfTab(first)};
  for (tabs::TabInterface* tab : pages)
    if (tab != first) indices.push_back(model->GetIndexOfTab(tab));
  model->AddToNewSplit(indices, visual, split_tabs::SplitTabCreatedSource::kDragAndDropTab);
  if (!window || !page || !IsIn(model, page.get())) return true;
  // The dropped page is where the preview showed it.
  if (const auto split = page->GetSplit()) {
    const std::vector<tabs::TabInterface*> joined = model->GetSplitData(*split)->ListTabs();
    DCHECK_EQ(joined.size(), pages.size());
    DCHECK(at < joined.size() && joined[at] == page.get());
  }
  if (pinned)
    for (tabs::TabInterface* tab : RowPages(model, page.get())) SetTabFolder(tab->GetContents(), folder);
  // The page that was dropped comes to the front, in its split view. (On the card of a Space the window does not show the page in front stays.)
  if (bring_front) model->ActivateTabAt(model->GetIndexOfTab(page.get()));
  if (window) {
    PlayInteractionFeedback(window->GetProfile(), /*reorder=*/true);
    RefreshSpaces(window.get(), false);
  }
  return true;
}

}  // namespace crescent
