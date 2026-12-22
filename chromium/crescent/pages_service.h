// Copyright 2026 Crescent Authors. MIT License.
// Your own pages in a regular Profile (v0.2 step 7, row 20; docs/plans/v0.2/themes-boosts-mods.md, B4): what pages/ holds, what each section has to show, and the runs of
// the `script` sections. A Private or Guest window has no service and is told nothing (pages_profile.h). UI thread; the files are read on a sequence of its own.
//
// A script runs only for a page that is shown (the visible tab of a shown window): at once when it never ran, then when its `every` has passed since it last ran, however
// often the page is opened again. It runs through the script runner (crescent/script_runner.h), so "Run my programs" and the checks of the file that declares it are the
// ones every program of yours gets. A page that does not read as it is now runs nothing.
#ifndef CRESCENT_PAGES_SERVICE_H_
#define CRESCENT_PAGES_SERVICE_H_

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "crescent/pages_read.h"
#include "crescent/pages_view.h"
#include "crescent/script_runner.h"

namespace crescent {

// A page that is hidden everywhere for this long is hidden for good: its programs are stopped.
inline constexpr base::TimeDelta kHiddenPageGrace = base::Seconds(5);
// What mods send reaches an open page this long after the first of it: at most four times a second.
inline constexpr base::TimeDelta kModNewsDelay = base::Milliseconds(250);

// What the service asks of the browser. The smoke has a stand-in.
class PagesHost {
 public:
  virtual ~PagesHost() = default;
  // Empty in safe mode: no pages.
  virtual base::FilePath ConfigFolder() = 0;
  // Why no program can start now, in a sentence; empty when one can.
  virtual std::string ProgramsRefusal() = 0;
  virtual uint64_t RunScript(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) = 0;
  virtual void CancelScript(uint64_t run) = 0;
};

class PagesService : public base::SupportsUserData::Data {
 public:
  explicit PagesService(std::unique_ptr<PagesHost> host);
  PagesService(const PagesService&) = delete;
  PagesService& operator=(const PagesService&) = delete;
  ~PagesService() override;

  // Reads pages/ again. The first read is the caller's to ask for.
  void Reload();
  bool loaded() const { return loaded_; }
  // Runs `done` once pages/ has been read: now when it has.
  void WhenLoaded(base::OnceClosure done);
  // `changed` runs after anything a page shows may be different. It asks for the page again.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed);

  // A page that is shown, once for each place it is shown.
  void AddViewer(const std::string& page);
  // One such place is hidden. When none is left, the page's programs are stopped unless it is shown again within kHiddenPageGrace.
  void HideViewer(const std::string& page);
  // One place that had the page is gone (closed, another document, its renderer gone), after HideViewer if it was shown. When no place shows it, stops them now.
  void StopIfUnshown(const std::string& page);
  // What the page `name` shows now (pages_view.h).
  base::DictValue PageDict(const std::string& name);
  // The bytes of an `html` section that may be shown; null for anything else.
  scoped_refptr<base::RefCountedString> HtmlFor(std::string_view page, std::string_view section) const;

  // ---- Mods ----

  // The mods that are installed and on. What a mod that is no longer among them sent is dropped.
  void SetModsOn(std::set<std::string> mods);
  // This mod was turned off, changed or removed: what it sent is dropped now.
  void ForgetMod(const std::string& mod_id);
  // chrome.crescent pages.list: the pages that have a section of this mod, and those sections only: [{name, title, sections: [{id}]}].
  base::ListValue ModPages(const std::string& mod_id) const;
  // chrome.crescent pages.setSection. Empty when taken, else "<CODE>: <sentence>". The caller has passed the gate.
  std::string SetModSection(const std::string& mod_id, const std::string& page, const std::string& section, const base::DictValue& data);
  // A page was shown: the callback gets its name and the mods (that are on) it has sections of. Not called when it has none.
  using PageShownCallback = base::RepeatingCallback<void(const std::string&, const std::set<std::string>&)>;
  base::CallbackListSubscription OnPageShown(PageShownCallback callback);
  void Shown(const std::string& page);

  // For the smoke: what the timer does.
  void TickForTesting() { Tick(); }

 private:
  struct Runtime {
    Runtime();
    ~Runtime();
    config::PageSection definition;
    SectionState state;
    uint64_t token = 0;  // says which Runtime an answer is for
    uint64_t run = 0;    // the runner's number while a script runs, else 0
    bool running = false;
  };

  void Read(SharedPagesSnapshot snapshot);
  // Why the programs of `page` may not run for what its files are now; false when they may.
  bool Unread(const LoadedPage& page) const;
  void StopRuns(const std::string& page);
  void DropModSections(const std::set<std::string>& kept);
  void Tick();
  Runtime& RuntimeFor(const std::string& page, const config::PageSection& section);
  void Drop(const std::string& key);
  void Ran(const std::string& key, uint64_t token, ScriptResult result);
  SectionState StateOf(const std::string& page, const config::PageSection& section) const;
  void Changed();

  std::unique_ptr<PagesHost> host_;
  scoped_refptr<base::SequencedTaskRunner> files_;
  SharedPagesSnapshot snapshot_;  // never null
  bool loaded_ = false;
  bool reading_ = false;
  bool read_again_ = false;
  std::map<std::string, std::unique_ptr<Runtime>> runtimes_;  // by "<page>/<section>"
  std::map<std::string, int> viewers_;                        // by page: the places it is shown
  std::map<std::string, base::OneShotTimer> leaving_;         // by page: it was hidden everywhere
  // When the program of a section was last asked to run, by "<page>/<section>/<script>". Kept whatever happens to the page.
  std::map<std::string, base::TimeTicks> ran_;
  base::OneShotTimer mod_news_;  // what mods sent reaches the pages when it fires
  std::set<std::string> mods_on_;
  uint64_t last_token_ = 0;
  std::vector<base::OnceClosure> waiting_;
  base::RepeatingClosureList changed_;
  base::RepeatingCallbackList<void(const std::string&, const std::set<std::string>&)> shown_;
  base::RepeatingTimer timer_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<PagesService> weak_{this};

 public:
  base::WeakPtr<PagesService> AsWeakPtr() { return weak_.GetWeakPtr(); }
};

}  // namespace crescent

#endif  // CRESCENT_PAGES_SERVICE_H_
