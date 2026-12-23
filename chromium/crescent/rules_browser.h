// Copyright 2026 Crescent Authors. MIT License.
// rules.toml in a window: what Cmd+D does with a new pin, which tabs are kept loaded, whether links on a page open in Peek, how long a tab may sit before it is
// archived, and what the file names that a Profile lacks. The rules and the pure decisions are crescent/rules_file.h.
// A Private or a Guest window has no rules: nothing here looks at its pages or says anything of them.
#ifndef CRESCENT_RULES_BROWSER_H_
#define CRESCENT_RULES_BROWSER_H_

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/prefs/pref_change_registrar.h"

class BrowserWindowInterface;
class Profile;

namespace content {
class WebContents;
}

namespace tabs {
class TabInterface;
}

namespace crescent {

class RuleKeepShare;

bool RulesApplyTo(Profile* profile);

// Cmd+D. Before chrome::PinTab, the tabs it will make pins of (the selected tabs that are not pins, when the tab in front is one of them); after it, each that did
// become a pin goes where the first rule that sets `pin_to` says. A tab that cannot be moved there (it was in a tab group or a split view before the pin, or the
// move is refused) stays a pin where it is, and a notice says so. The window stays in its Space.
// Each tab, and whether it was in a tab group or a split view before the pin (which takes a tab out of its group).
using TabsToBePinned = std::vector<std::pair<base::WeakPtr<tabs::TabInterface>, bool>>;
TabsToBePinned TabsAboutToBePinned(BrowserWindowInterface* browser);
void PinByRules(BrowserWindowInterface* browser, const TabsToBePinned& tabs);

// Each of these asks the rules about the page's address and title of this moment.
// Whether links on `source` open in Peek, when the Profile's own switch is `setting`: asked by each way into Peek (crescent/peek.cc).
bool PeekOnForPage(content::WebContents* source, bool setting);
// How long `tab` may sit unused before the auto-archive pass takes it, in hours (0: never), when the Profile's choice is `profile_hours`.
int ArchiveHoursFor(tabs::TabInterface* tab, int profile_hours);

// Why links.toml's routes cannot be copied as rules without changing where a link goes, as a sentence for the person; empty when they can. Looks at the Profiles
// that are loaded.
std::u16string WhyLinksCannotBeCopied();

// What rules name that `profile` lacks, for Settings > Links.
std::vector<std::string> RuleNotesFor(Profile* profile);
// The same for every Profile that is loaded, to config-status.json.
void PublishRuleNotes();

// One per normal window that is not Private. Keeps loaded the tabs a rule says to (kMaxRuleKeptTabsPerWindow of them: the first to match, RuleKeepShare), looking
// at one tab when it arrives or its address or title changes and at all of them when the rules are read again; and publishes the notes again when the rules, the
// Profiles' names, or the Profile's Spaces or folders change.
class RulesWindowWatch : public TabStripModelObserver {
 public:
  explicit RulesWindowWatch(BrowserWindowInterface* browser);
  RulesWindowWatch(const RulesWindowWatch&) = delete;
  RulesWindowWatch& operator=(const RulesWindowWatch&) = delete;
  ~RulesWindowWatch() override;

  // TabStripModelObserver
  void OnTabStripModelChanged(TabStripModel* model, const TabStripModelChange& change, const TabStripSelectionChange& selection) override;

 private:
  class Page;  // one tab's page, watched for its address and title

  void Changed();  // the rules or the names changed
  void Watch(content::WebContents* contents);
  void Forget(content::WebContents* contents);
  void Queue(content::WebContents* contents);  // Apply, once, in a task of its own
  void Apply();
  void Look(content::WebContents* contents);  // what the rules say of one page
  void SetFlag(content::WebContents* contents, const Page& page);
  void SetOverCap(bool over);

  const base::WeakPtr<BrowserWindowInterface> browser_;
  std::map<content::WebContents*, std::unique_ptr<Page>> pages_;  // every tab's, while a rule keeps anything
  std::map<int, content::WebContents*> numbers_;                  // the same, by the number RuleKeepShare knows them by
  std::vector<content::WebContents*> changed_;                    // the pages Apply is to look at, in the order they changed
  std::unique_ptr<RuleKeepShare> share_;
  int next_number_ = 0;
  bool wanted_ = false;    // some rule keeps pages loaded
  bool queued_ = false;
  bool over_cap_ = false;  // more tabs match than are kept
  PrefChangeRegistrar prefs_;
  base::CallbackListSubscription rules_subscription_;
  base::CallbackListSubscription names_subscription_;
  base::WeakPtrFactory<RulesWindowWatch> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_RULES_BROWSER_H_
