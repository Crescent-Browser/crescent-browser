// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/content_blocking_site.h"
#include "crescent/profile_handoff.h"
#include "crescent/keyboard_parity.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"

#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/web_contents.h"
#include "crescent/command_bar.h"
#include "crescent/folder_registry.h"
#include "crescent/onboarding.h"
#include "crescent/peek.h"
#include "crescent/quick_window.h"
#include "crescent/row_block.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/link_copy.h"
#include "crescent/start_page.h"
#include "crescent/split_layout.h"
#include "crescent/split_row.h"
#include "crescent/space_row.h"
#include "crescent/split_widths.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"

namespace crescent {
namespace {

bool IsNormalWindow(BrowserWindowInterface* browser) {
  return browser &&
         browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL;
}

// Go to Space N counts the whole row of the sidebar's bottom row, across
// Profiles, in the order it shows (crescent/space_row.h): the Nth icon.
// Nothing in a window the footer's icons do not act from: the same rule as a
// click on one (a normal window of a regular Profile, not guest or off the
// record). The window's own Profile having Spaces does not matter: the row is
// every Profile's.
std::vector<SpaceRowEntry> SpaceRowForWindow(BrowserWindowInterface* browser) {
  if (!IsNormalWindow(browser) || !browser->GetProfile()->IsRegularProfile()) {
    return {};
  }
  return CurrentSpaceRow();
}
std::vector<SpaceRowItem> SpaceRowItems(const std::vector<SpaceRowEntry>& row) {
  std::vector<SpaceRowItem> items;
  for (const auto& entry : row) items.push_back({SpaceRowProfileName(entry.profile), entry.space});
  return items;
}

std::vector<tabs::TabInterface*> ActiveSplitTabs(
    BrowserWindowInterface* browser) {
  if (!browser) {
    return {};
  }
  auto* model = browser->GetTabStripModel();
  auto* tab = model->GetActiveTab();
  if (!tab) {
    return {};
  }
  const auto split = tab->GetSplit();
  if (!split) {
    return {};
  }
  auto* data = model->GetSplitData(*split);
  return data ? data->ListTabs() : std::vector<tabs::TabInterface*>();
}

int ActivePaneIndex(BrowserWindowInterface* browser,
                    const std::vector<tabs::TabInterface*>& panes) {
  auto* active = browser->GetTabStripModel()->GetActiveTab();
  for (size_t i = 0; i < panes.size(); ++i) {
    if (panes[i] == active) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void ActivatePane(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  auto* model = browser->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab);
  if (index != TabStripModel::kNoTab) {
    model->ActivateTabAt(index);
  }
}

bool CanUseFolderShortcuts(BrowserWindowInterface* browser) {
  if (!IsNormalWindow(browser) || browser->GetProfile()->IsOffTheRecord()) {
    return false;
  }
  auto* prefs = browser->GetProfile()->GetPrefs();
  return CanUseSpaces(browser) && HasWritableWorkspaceRegistry(prefs) &&
         HasWritableSidebarFolders(prefs);
}

// Collapses or expands every folder in the active Space; returns whether any
// folder would change.
bool SetAllFoldersCollapsed(BrowserWindowInterface* browser,
                            bool collapsed,
                            bool apply) {
  if (!CanUseFolderShortcuts(browser)) {
    return false;
  }
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto* folders = draft.FindList("folders");
  if (!folders) {
    return false;
  }
  const auto space = ActiveSpace(browser);
  std::vector<std::string> targets;
  for (const auto& value : *folders) {
    if (!value.is_dict()) {
      continue;
    }
    const auto* id = value.GetDict().FindString("id");
    if (id && IsFolderInSpace(draft, spaces, *id, space) &&
        IsSidebarFolderCollapsed(value.GetDict()) != collapsed) {
      targets.push_back(*id);
    }
  }
  if (targets.empty() || !apply) {
    return !targets.empty();
  }
  for (const auto& id : targets) {
    if (!SetSidebarFolderCollapsed(draft, spaces, id, collapsed)) {
      return false;
    }
  }
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
  RefreshSpaces(browser, false);
  return true;
}

}  // namespace

int GoToSpaceCommandFor(BrowserWindowInterface* browser, const base::FilePath& profile, const std::string& space_id) {
  const std::vector<SpaceRowEntry> row = SpaceRowForWindow(browser);
  const int offset = GoToSpaceOffsetFor(SpaceRowItems(row), {SpaceRowProfileName(profile), space_id},
                                        kGoToSpaceLastCommand - kGoToSpaceFirstCommand);
  return offset < 0 ? 0 : kGoToSpaceFirstCommand + offset;
}

bool CanRunKeyboardParityCommand(BrowserWindowInterface* browser,
                                 int command) {
  if (!browser) {
    return false;
  }
  // What a line of keybindings.toml runs (crescent/settings_shortcuts.h).
  if (IsKeybindingTargetId(command)) {
    if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || !ActiveFileKeymap().targets.contains(command)) return false;
    return command != kAddLeftSplitKeyId || CanRunCommandBarCommand(browser, kSplitRightCommandBarCommand);
  }
  if (command >= kGoToSpaceFirstCommand && command <= kGoToSpaceLastCommand) {
    return GoToSpacePick(SpaceRowForWindow(browser).size(), command - kGoToSpaceFirstCommand).has_value();
  }
  if (command >= kFocusSplitPaneFirstCommand &&
      command <= kFocusSplitPaneLastCommand) {
    const auto panes = ActiveSplitTabs(browser);
    return static_cast<size_t>(command - kFocusSplitPaneFirstCommand) <
           panes.size();
  }
  if (IsCommandBarCommand(command)) {
    return CanRunCommandBarCommand(browser, command);
  }
  switch (command) {
    case kNextSpaceCommand:
    case kPreviousSpaceCommand:
      // Spaces of every Profile form one sequence (Arc parity).
      return CanStepSpace(browser, command == kNextSpaceCommand ? 1 : -1);
    case kCloseSplitPaneCommand: {
      // No page of a pinned split view closes alone (crescent/split_row.h).
      const auto panes = ActiveSplitTabs(browser);
      return panes.size() > 1 && SplitPageShowsClose(panes.front()->IsPinned(), /*shown=*/true);
    }
    case kNextSplitPaneCommand:
    case kPreviousSplitPaneCommand:
    case kSeparateSplitCommand:
      return ActiveSplitTabs(browser).size() > 1;
    case kCollapseAllFoldersCommand:
      return SetAllFoldersCollapsed(browser, true, /*apply=*/false);
    case kExpandAllFoldersCommand:
      return SetAllFoldersCollapsed(browser, false, /*apply=*/false);
    case kViewArchiveCommand:
    case kViewAllSnoozedCommand:
      return CanUseArchive(browser);
    case kToggleSiteBlockingCommand:
      return CanToggleSiteBlocking(browser);
    case kNewLittleCrescentWindowCommand:
      // As the global hotkey does: a Quick Window on the Start Page, for this window's Profile (not a Private one).
      return browser->GetProfile() && !browser->GetProfile()->IsOffTheRecord() && CanOpenQuickWindow(browser->GetProfile());
    case kToggleFavoriteCommand: {
      auto* tab = browser->GetTabStripModel()->GetActiveTab();
      return browser->GetType() == BrowserWindowInterface::TYPE_NORMAL && tab &&
             !tab->IsSplit();
    }
  }
  return false;
}

void RunKeyboardParityCommand(BrowserWindowInterface* browser, int command) {
  if (!CanRunKeyboardParityCommand(browser, command)) {
    return;
  }
  if (IsKeybindingTargetId(command)) {
    // Run at once, before this returns.
    DispatchKeybindingTarget(command, {
        .add_left_split = base::BindRepeating([](BrowserWindowInterface* window) { AddSplitOnLeft(window); }, base::Unretained(browser)),
        .welcome = base::BindRepeating([](BrowserWindowInterface* window) { ShowCrescentWelcome(window); }, base::Unretained(browser)),
        .getting_started = base::BindRepeating([](BrowserWindowInterface* window) { ShowCrescentGuide(window); }, base::Unretained(browser)),
        .entry = base::BindRepeating([](BrowserWindowInterface* window, const std::string& id) { RunCommandFileEntry(window, id); },
                                     base::Unretained(browser)),
    });
    return;
  }
  if (command >= kGoToSpaceFirstCommand && command <= kGoToSpaceLastCommand) {
    // As a click on the icon: another Profile's Space is loaded and takes this window.
    const auto row = SpaceRowForWindow(browser);
    const auto pick = GoToSpacePick(row.size(), command - kGoToSpaceFirstCommand);
    if (!pick) return;
    const SpaceRowEntry& entry = row[*pick];
    SelectSpaceFromIcon(browser, entry.profile, entry.space);
    return;
  }
  if (command >= kFocusSplitPaneFirstCommand &&
      command <= kFocusSplitPaneLastCommand) {
    ActivatePane(browser,
                 ActiveSplitTabs(browser)[command - kFocusSplitPaneFirstCommand]);
    return;
  }
  if (IsCommandBarCommand(command)) {
    RunCommandBarCommand(browser, command);
    return;
  }
  switch (command) {
    case kNextSpaceCommand:
    case kPreviousSpaceCommand:
      StepSpace(browser, command == kNextSpaceCommand ? 1 : -1);
      return;
    case kCloseSplitPaneCommand: {
      // Close only the focused pane (archived like Cmd+W; the split
      // dissolves). Re-activating it first drops any extra multi-selection,
      // so CloseTab sees just the split pair and closes the active pane.
      auto* model = browser->GetTabStripModel();
      model->ActivateTabAt(model->active_index());
      chrome::ExecuteCommand(browser, IDC_CLOSE_TAB);
      return;
    }
    case kNextSplitPaneCommand:
    case kPreviousSplitPaneCommand: {
      const auto panes = ActiveSplitTabs(browser);
      const int size = static_cast<int>(panes.size());
      const int index = ActivePaneIndex(browser, panes);
      if (index < 0) {
        return;
      }
      const int delta = command == kNextSplitPaneCommand ? 1 : size - 1;
      ActivatePane(browser, panes[(index + delta) % size]);
      return;
    }
    case kSeparateSplitCommand: {
      auto* model = browser->GetTabStripModel();
      if (const auto split = model->GetActiveTab()->GetSplit()) {
        model->RemoveSplit(*split);
      }
      return;
    }
    case kCollapseAllFoldersCommand:
      SetAllFoldersCollapsed(browser, true, /*apply=*/true);
      return;
    case kExpandAllFoldersCommand:
      SetAllFoldersCollapsed(browser, false, /*apply=*/true);
      return;
    case kViewArchiveCommand:
      ShowArchive(browser);
      return;
    case kViewAllSnoozedCommand:
      ShowAllSnoozed(browser);
      return;
    case kToggleSiteBlockingCommand:
      ToggleSiteBlocking(browser);
      return;
    case kNewLittleCrescentWindowCommand:
      OpenQuickWindowFromHotkey(browser->GetProfile());
      return;
    case kToggleFavoriteCommand:
      ToggleFavorite(browser, browser->GetTabStripModel()->GetActiveTab());
      return;
  }
}

bool PlaceFavorite(BrowserWindowInterface* browser, tabs::TabInterface* tab, std::optional<int> slot) {
  return PlaceFavorites(browser, {tab}, slot);
}

bool PlaceFavorites(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& tabs, std::optional<int> slot) {
  TabStripModel* model = browser->GetTabStripModel();
  if (std::ranges::any_of(tabs, [model](tabs::TabInterface* tab) { return model->GetIndexOfTab(tab) == TabStripModel::kNoTab; })) return false;
  // The Favorites in the order they are to have. They are first in the strip, so a tab's place among them is its index. (A tab that has just stopped being one is put after them.)
  std::vector<tabs::TabInterface*> order;
  for (tabs::TabInterface* other : *model) {
    if (!other->IsPinned()) break;  // (the pinned tabs are first)
    if (IsFavorite(other->GetContents())) order.push_back(other);
  }
  order = WithBlockAt(std::move(order), tabs, slot && *slot >= 0 ? static_cast<size_t>(*slot) : model->count());
  bool moved = false;
  for (int i = 0; i < static_cast<int>(order.size()); ++i) {
    if (const int at = model->GetIndexOfTab(order[i]); at != i) {
      model->MoveWebContentsAt(at, i, /*select_after_move=*/false);
      moved = true;
    }
  }
  return moved;
}

bool ToggleFavorite(BrowserWindowInterface* browser, tabs::TabInterface* tab, std::optional<int> slot) {
  if (!browser || !tab || tab->IsSplit()) return false;
  TabStripModel* model = browser->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) return false;
  content::WebContents* contents = tab->GetContents();
  const bool favorite = !IsFavorite(contents);
  if (favorite) MakeFavorite(browser, tab);
  else SetFavorite(contents, false);
  // Favorites stay first among pinned tabs, in their existing order; a new
  // Favorite joins the end of the grid (or takes the slot opened for it), a
  // removed one heads the pinned rows.
  PlaceFavorite(browser, tab, favorite ? slot : std::nullopt);
  // Let the sidebar re-lay out (Favorites show in every Space).
  RefreshSpaces(browser, /*follow_active=*/false);
  contents->NotifyNavigationStateChanged(content::INVALIDATE_TYPE_TAB);
  return true;
}

bool MakeFavorite(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  TabStripModel* model = browser->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab);
  content::WebContents* contents = tab->GetContents();
  if (index == TabStripModel::kNoTab || tab->IsSplit() || IsFavorite(contents)) return false;
  if (!tab->IsPinned()) model->SetTabPinned(index, true);
  // A Favorite lives in the grid, not in a folder (as in Arc).
  SetTabFolder(contents, "");
  SetFavorite(contents, true);
  contents->NotifyNavigationStateChanged(content::INVALIDATE_TYPE_TAB);
  return true;
}

void ShowCopiedURLToast(BrowserWindowInterface* browser) {
  if (auto* controller = ToastController::From(browser)) {
    ToastParams params(ToastId::kCrescentURLCopied);
    params.body_string_override = u"Copied Current URL";
    controller->MaybeShowToast(std::move(params));
  }
}

void ShowNoLinkToast(BrowserWindowInterface* browser) {
  if (auto* controller = ToastController::From(browser)) {
    ToastParams params(ToastId::kCrescentPressAgain);
    params.body_string_override = u"This page has no link to copy";
    controller->MaybeShowToast(std::move(params));
  }
}

namespace {
// The text a copy of `contents` would write: its clean link, or its Markdown link.
std::string CopyText(content::WebContents* contents, bool markdown) {
  const GURL address = CopyableAddress(contents);
  if (address.is_empty()) return std::string();
  if (!markdown) return address.spec();
  // The title of the page the address belongs to (the visible entry), not of the last one shown.
  const auto* entry = contents->GetController().GetVisibleEntry();
  return MarkdownCopyLink(address, entry ? base::UTF16ToUTF8(entry->GetTitle()) : std::string());
}
void WriteToClipboard(BrowserWindowInterface* browser, const std::string& text) {
  ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
  if (browser->GetProfile()->IsOffTheRecord()) writer.MarkAsOffTheRecord();
  writer.WriteText(base::UTF8ToUTF16(text));
}
}  // namespace

GURL CopyableAddress(content::WebContents* contents) {
  if (!contents) return GURL();
  const GURL& shown = ShownAddress(contents->GetVisibleURL(), contents->GetLastCommittedURL());
  if (IsNewTabPageURL(shown) || !HasCopyableAddress(shown)) return GURL();
  return CleanCopyURL(shown);
}

GURL CopyableTabAddress(tabs::TabInterface* tab) {
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  if (!contents) return GURL();
  if (IsStashed(contents)) {
    const GURL saved = SavedURL(contents);
    return IsNewTabPageURL(saved) || !HasCopyableAddress(saved) ? GURL() : CleanCopyURL(saved);
  }
  return CopyableAddress(contents);
}

bool CopyCleanLink(BrowserWindowInterface* browser, content::WebContents* contents) {
  const std::string link = CopyText(contents, /*markdown=*/false);
  if (!browser || link.empty()) return false;
  WriteToClipboard(browser, link);
  return true;
}

void CopyCurrentPageLink(BrowserWindowInterface* browser, bool markdown) {
  if (!browser) return;
  // A Peek over the page shows its own page: that is the address the person sees.
  content::WebContents* shown = ShownPeekPage(browser);
  const std::string text = CopyText(shown ? shown : browser->GetTabStripModel()->GetActiveWebContents(), markdown);
  if (text.empty()) {
    // A page with no link says so; the key does nothing else (it must not fall to another command).
    ShowNoLinkToast(browser);
    return;
  }
  WriteToClipboard(browser, text);
  if (!markdown) ShowCopiedURLToast(browser);
}

bool MoveSplitPane(BrowserWindowInterface* browser, tabs::TabInterface* tab, bool later) {
  if (!browser || !tab || !tab->IsSplit()) return false;
  TabStripModel* model = browser->GetTabStripModel();
  const int at = model->GetIndexOfTab(tab);
  const int neighbour = later ? at + 1 : at - 1;
  if (at == TabStripModel::kNoTab || !model->ContainsIndex(neighbour) ||
      model->GetTabAtIndex(neighbour)->GetSplit() != tab->GetSplit())
    return false;
  // Moving re-forms the split (a new identity) and shows it at once, so the widths its dividers were left at are
  // kept for the new order first: the two pages swap their shares.
  auto order = model->GetSplitData(*tab->GetSplit())->ListTabs();
  std::vector<double> widths = SavedSplitWidths(browser, order);
  const size_t first = static_cast<size_t>(
      std::ranges::find(order, model->GetTabAtIndex(later ? at : neighbour)) - order.begin());
  if (widths.size() > first + 1) {
    std::swap(order[first], order[first + 1]);
    std::swap(widths[first], widths[first + 1]);
    SaveSplitWidths(browser, order, widths);
  }
  // The earlier of the two moves one place later, as reversing a pair does.
  model->MoveWebContentsAt(later ? at : neighbour, (later ? at : neighbour) + 1, false);
  return true;
}

void SeparateSplitPane(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  if (!browser || !tab || !tab->IsSplit()) return;
  TabStripModel* model = browser->GetTabStripModel();
  const bool pair = model->GetSplitData(*tab->GetSplit())->ListTabs().size() <= 2;
  TakeOutOfSplit(browser, tab);
  if (!pair) model->ActivateTabAt(model->GetIndexOfTab(tab));
}

void TakeOutOfSplit(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  if (!browser || !tab || !tab->IsSplit()) return;
  TabStripModel* model = browser->GetTabStripModel();
  const split_tabs::SplitTabId split = *tab->GetSplit();
  const std::vector<tabs::TabInterface*> members = model->GetSplitData(split)->ListTabs();
  if (members.size() <= 2) {
    model->RemoveSplit(split);
    return;
  }
  split_tabs::SplitTabVisualData visual = *model->GetSplitData(split)->visual_data();
  std::vector<double> widths = SavedSplitWidths(browser, members);
  const auto position = std::ranges::find(members, tab) - members.begin();
  std::vector<tabs::TabInterface*> remaining = members;
  std::erase(remaining, tab);
  model->RemoveSplit(split);
  // The page leaves from the end of the run, so the others stay side by side.
  const int last = model->GetIndexOfTab(members.back());
  const int from = model->GetIndexOfTab(tab);
  if (from != last) model->MoveWebContentsAt(from, last, /*select_after_move=*/false);
  std::vector<int> indices;
  for (auto* member : remaining) indices.push_back(model->GetIndexOfTab(member));
  std::ranges::sort(indices);
  if (!widths.empty())
    SaveSplitWidths(browser, remaining, RemovePane(widths, static_cast<int>(position)));
  visual.set_split_ratio(0.5);
  model->AddToNewSplit(indices, visual, split_tabs::SplitTabCreatedSource::kTabContextMenu);
}

void CopySplitLinks(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  if (!browser || !tab) return;
  std::vector<tabs::TabInterface*> pages = {tab};
  if (const auto split = tab->GetSplit()) pages = browser->GetTabStripModel()->GetSplitData(*split)->ListTabs();
  std::string text;
  for (auto* page : pages) {
    const std::string link = CopyText(page->GetContents(), /*markdown=*/false);
    if (link.empty()) continue;
    if (!text.empty()) text += "\n";
    text += link;
  }
  if (text.empty()) return;
  WriteToClipboard(browser, text);
  if (auto* controller = ToastController::From(browser)) {
    ToastParams params(ToastId::kCrescentSplitLinks);
    params.body_string_override = u"Copied Split Links";
    controller->MaybeShowToast(std::move(params));
  }
}

}  // namespace crescent
