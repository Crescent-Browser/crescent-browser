// Copyright 2026 Crescent Authors. MIT License.
// rules.toml in a window: see rules_browser.h.
#include "crescent/rules_browser.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"  // TabFolder
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/config_service.h"
#include "crescent/folder_registry.h"
#include "crescent/keep_loaded.h"
#include "crescent/link_file_routes.h"
#include "crescent/notices.h"
#include "crescent/residency.h"
#include "crescent/rules_file.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "native/core/config/commands_map.h"  // ShownText

namespace crescent {

namespace {

// Windows with more tabs a rule would keep loaded than it may, for the note.
int g_windows_over_cap = 0;

// What the rules say of the page in `contents` now; nothing for a Private or a Guest window's page.
config::RuleOutcome OutcomeFor(content::WebContents* contents) {
  if (!contents || RulesFile::Get().rules().rules.empty()) return config::RuleOutcome();
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!RulesApplyTo(profile)) return config::RuleOutcome();
  return RuleOutcomeForPage(contents->GetLastCommittedURL(), base::UTF16ToUTF8(contents->GetTitle()), LinkRouteProfileName(profile),
                            profile->GetPrefs()->GetDict(kWorkspaceRegistryPref));
}

}  // namespace

bool RulesApplyTo(Profile* profile) { return profile && !profile->IsOffTheRecord() && !profile->IsGuestSession(); }

bool PeekOnForPage(content::WebContents* source, bool setting) { return PeekWithRule(OutcomeFor(source), setting); }

int ArchiveHoursFor(tabs::TabInterface* tab, int profile_hours) {
  const config::RuleOutcome outcome = OutcomeFor(tab ? tab->GetContents() : nullptr);
  // A rule's time never closes a tab that is busy (0: not at this pass); the next pass looks again.
  if (outcome.archive_hours && ArchiveByRuleWaits(TabResidencyFacts(tab))) return 0;
  return ArchiveHoursWithRule(outcome, profile_hours);
}

TabsToBePinned TabsAboutToBePinned(BrowserWindowInterface* browser) {
  TabsToBePinned tabs;
  if (!browser || !RulesApplyTo(browser->GetProfile()) || RulesFile::Get().rules().rules.empty()) return tabs;
  TabStripModel* model = browser->GetTabStripModel();
  const int active = model->active_index();
  if (active == TabStripModel::kNoTab) return tabs;
  // As TabStripModel's toggle reads it: the selection when the tab in front is part of it.
  const bool all_selected = model->IsTabSelected(active);
  for (int index = 0; index < model->count(); ++index) {
    if (all_selected ? !model->IsTabSelected(index) : index != active) continue;
    tabs::TabInterface* tab = model->GetTabAtIndex(index);
    if (!tab->IsPinned()) tabs.emplace_back(tab->GetWeakPtr(), tab->GetGroup().has_value() || tab->IsSplit());
  }
  return tabs;
}

void PinByRules(BrowserWindowInterface* browser, const TabsToBePinned& tabs) {
  if (!browser || !RulesApplyTo(browser->GetProfile())) return;
  Profile* profile = browser->GetProfile();
  PrefService* prefs = profile->GetPrefs();
  std::u16string went;
  std::u16string held;
  for (const auto& [weak, was_grouped_or_split] : tabs) {
    tabs::TabInterface* tab = weak.get();
    if (!tab || tab->GetBrowserWindowInterface() != browser || !tab->IsPinned()) continue;
    const config::RuleOutcome outcome = OutcomeFor(tab->GetContents());
    if (!outcome.pin_to) continue;
    const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
    const std::string current = SpaceForTab(browser, tab);
    const RulePinPlace place = DecideRulePin(outcome, current, NamedSpacesFrom(registry, prefs->GetDict(kSidebarFoldersPref)));
    if (!place.move) {
      if (!place.notice.empty()) held = place.notice;
      continue;
    }
    // Where the rule says already: nothing to do and nothing to say.
    if (place.space == current && place.folder == TabFolder(tab->GetContents())) continue;
    MoveTarget target;
    target.space = place.space;
    target.folder = place.folder;
    target.follow = false;
    if (!RulePinMayMove(place, current, was_grouped_or_split) || !MoveTabsTo({tab}, target)) {
      held = place.held;
    } else if (!place.notice.empty()) {
      went = place.notice;
    }
  }
  // A tab that stayed is the thing to say when one did.
  if (const std::u16string& notice = held.empty() ? went : held; !notice.empty()) ShowTextNotice(browser, notice);
}

std::u16string WhyLinksCannotBeCopied() {
  auto* manager = g_browser_process->profile_manager();
  if (!manager) return std::u16string();
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (!RulesApplyTo(profile)) continue;
    const std::string name = LinkRouteProfileName(profile);
    const auto shared = SharedSpaceOfARoute(LinkFileRoutes::Get().routes(), name, profile->GetPrefs()->GetDict(kWorkspaceRegistryPref));
    if (shared) {
      return base::UTF8ToUTF16("Profile " + config::ShownText(name) + " has two Spaces named " + config::ShownText(*shared) +
                               ". links.toml sends its links to the first of them, and a rule refuses a name two Spaces share. Rename one of them first.");
    }
  }
  return std::u16string();
}

std::vector<std::string> RuleNotesFor(Profile* profile) {
  if (!RulesApplyTo(profile)) return {};
  PrefService* prefs = profile->GetPrefs();
  return RuleNotesForProfile(LinkRouteProfileName(profile), prefs->GetDict(kWorkspaceRegistryPref), prefs->GetDict(kSidebarFoldersPref),
                             LinkFileRoutes::Get().profile_names());
}

void PublishRuleNotes() {
  ConfigService* service = ConfigService::Get();
  if (!service) return;
  std::vector<std::string> notes;
  if (auto* manager = g_browser_process->profile_manager(); manager && !RulesFile::Get().rules().rules.empty()) {
    for (Profile* profile : manager->GetLoadedProfiles()) {
      for (std::string& note : RuleNotesFor(profile)) {
        if (std::ranges::find(notes, note) == notes.end()) notes.push_back(std::move(note));
      }
    }
  }
  if (g_windows_over_cap > 0) {
    notes.push_back("more than " + base::NumberToString(kMaxRuleKeptTabsPerWindow) + " tabs of a window match keep_loaded; the rest are not kept loaded");
  }
  // In one order whatever order the Profiles loaded in, so the file is not written again for nothing.
  std::ranges::sort(notes);
  service->SetRulesNotes(std::move(notes));
}

class RulesWindowWatch::Page : public content::WebContentsObserver {
 public:
  Page(content::WebContents* contents, int number, base::RepeatingCallback<void(content::WebContents*)> changed)
      : content::WebContentsObserver(contents), number_(number), changed_(std::move(changed)) {}
  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame() && handle->HasCommitted()) changed_.Run(web_contents());
  }
  void TitleWasSet(content::NavigationEntry*) override { changed_.Run(web_contents()); }

  int number() const { return number_; }
  const std::string& rule() const { return rule_; }  // the rule that keeps this page, if one does, place or no place
  void set_rule(std::string rule) { rule_ = std::move(rule); }

 private:
  const int number_;
  std::string rule_;
  const base::RepeatingCallback<void(content::WebContents*)> changed_;
};

RulesWindowWatch::RulesWindowWatch(BrowserWindowInterface* browser) : browser_(browser->GetWeakPtr()), share_(std::make_unique<RuleKeepShare>()) {
  prefs_.Init(browser->GetProfile()->GetPrefs());
  const auto notes = base::BindRepeating(&PublishRuleNotes);
  prefs_.Add(kWorkspaceRegistryPref, notes);
  prefs_.Add(kSidebarFoldersPref, notes);
  const auto again = base::BindRepeating(&RulesWindowWatch::Changed, base::Unretained(this));
  rules_subscription_ = RulesFile::Get().Subscribe(again);
  names_subscription_ = LinkFileRoutes::Get().Subscribe(again);
  browser->GetTabStripModel()->AddObserver(this);
  Changed();
}

RulesWindowWatch::~RulesWindowWatch() { SetOverCap(false); }

void RulesWindowWatch::OnTabStripModelChanged(TabStripModel*, const TabStripModelChange& change, const TabStripSelectionChange&) {
  // Without a rule that keeps anything, no page is looked at. Each tab that comes or goes is the only one looked at.
  if (!wanted_) return;
  if (change.type() == TabStripModelChange::kInserted) {
    for (const auto& added : change.GetInsert()->contents) {
      Watch(added.contents);
      Queue(added.contents);
    }
  } else if (change.type() == TabStripModelChange::kRemoved) {
    for (const auto& removed : change.GetRemove()->contents) Forget(removed.contents);
  } else if (change.type() == TabStripModelChange::kReplaced) {
    Forget(change.GetReplace()->old_contents);
    Watch(change.GetReplace()->new_contents);
    Queue(change.GetReplace()->new_contents);
  }
}

void RulesWindowWatch::Changed() {
  PublishRuleNotes();
  if (!browser_) return;
  wanted_ = std::ranges::any_of(RulesFile::Get().rules().rules, [](const config::Rule& rule) { return rule.keep_loaded.value_or(false); });
  if (!wanted_) {
    // What a rule kept before is let go.
    for (const auto& [contents, page] : pages_) SetTabKeptByRule(tabs::TabInterface::MaybeGetFromContents(contents), std::string());
    pages_.clear();
    numbers_.clear();
    changed_.clear();
    share_ = std::make_unique<RuleKeepShare>();
    SetOverCap(false);
    return;
  }
  // In the strip's order, so the first of them have the places when the rules are first read.
  TabStripModel* model = browser_->GetTabStripModel();
  for (int index = 0; index < model->count(); ++index) {
    content::WebContents* contents = model->GetTabAtIndex(index)->GetContents();
    Watch(contents);
    Queue(contents);
  }
}

void RulesWindowWatch::Watch(content::WebContents* contents) {
  if (!contents || pages_.contains(contents)) return;
  const int number = next_number_++;
  pages_[contents] = std::make_unique<Page>(contents, number, base::BindRepeating(&RulesWindowWatch::Queue, base::Unretained(this)));
  numbers_[number] = contents;
}

void RulesWindowWatch::Forget(content::WebContents* contents) {
  const auto found = pages_.find(contents);
  if (found == pages_.end()) return;
  const int number = found->second->number();
  numbers_.erase(number);
  pages_.erase(found);
  std::erase(changed_, contents);
  // A place that is free now goes to the page that waited longest, which is looked at.
  if (const std::optional<int> next = share_->Set(number, false)) Queue(numbers_[*next]);
  SetOverCap(share_->over());
}

void RulesWindowWatch::Queue(content::WebContents* contents) {
  if (std::ranges::find(changed_, contents) == changed_.end()) changed_.push_back(contents);
  if (queued_) return;
  queued_ = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&RulesWindowWatch::Apply, weak_.GetWeakPtr()));
}

void RulesWindowWatch::Apply() {
  queued_ = false;
  if (!browser_) return;
  // One at a time from the front: a look may queue a page again.
  while (!changed_.empty()) {
    content::WebContents* contents = changed_.front();
    changed_.erase(changed_.begin());
    Look(contents);
  }
  SetOverCap(share_->over());
}

void RulesWindowWatch::Look(content::WebContents* contents) {
  const auto found = pages_.find(contents);
  if (found == pages_.end()) return;
  Page& page = *found->second;
  const config::RuleOutcome outcome = OutcomeFor(contents);
  page.set_rule(outcome.keep_loaded && outcome.keep_loaded->value ? outcome.keep_loaded->rule : std::string());
  // A tab the person keeps loaded already takes none of the rules' places.
  const std::optional<int> next = share_->Set(page.number(), !page.rule().empty() && !IsKeptLoadedByPerson(contents));
  SetFlag(contents, page);
  if (next) Queue(numbers_[*next]);
}

void RulesWindowWatch::SetFlag(content::WebContents* contents, const Page& page) {
  const bool has = share_->kept(page.number()) || IsKeptLoadedByPerson(contents);
  SetTabKeptByRule(tabs::TabInterface::MaybeGetFromContents(contents), has ? page.rule() : std::string());
}

void RulesWindowWatch::SetOverCap(bool over) {
  if (over == over_cap_) return;
  over_cap_ = over;
  g_windows_over_cap += over ? 1 : -1;
  PublishRuleNotes();
}

}  // namespace crescent
