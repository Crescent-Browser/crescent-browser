// Copyright 2026 Crescent Authors. MIT License.
// Your own pages in a regular Profile (v0.2 step 7, row 20; docs/plans/v0.2/themes-boosts-mods.md, B4): what pages/ holds, what each section has to show, and the runs of
// the `script` sections. A Private or Guest window has no service and is told nothing (pages_profile.h). UI thread; the files are read on a sequence of its own.
//
// A `feed` or `calendar` section is fetched (crescent/pages_fetch.h) only for a page that is shown, and only from a host the person allowed in that page: the host
// keeps the answer with the page's id in Local State, never in the config folder. A new host asks again.
//
// An `unwatched` section is a fetched section that also needs the person's second OK, for the hosts whose history the page reads (native/core/config/history_match.h),
// kept in the Profile's preferences with the page's id and exactly those hosts: a page that names other hosts, or the same ones no more, loses it. The history is asked in
// the browser and thrown away with the answer: what is kept, in memory only, is the entries of the feed that are shown. A deletion of history drops them at once and they
// are worked out again. The fetch is the same whatever the history holds.
//
// A script runs only for a page that is shown (the visible tab of a shown window): at once when it never ran, then when its `every` has passed since it last ran, however
// often the page is opened again. It runs through the script runner (crescent/script_runner.h), so "Run my programs" and the checks of the file that declares it are the
// ones every program of yours gets. A page that does not read as it is now runs and loads nothing.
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
#include "base/task/cancelable_task_tracker.h"
#include "base/sequence_checker.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "crescent/history_source.h"
#include "crescent/pages_fetch.h"
#include "crescent/pages_read.h"
#include "crescent/pages_view.h"
#include "crescent/script_runner.h"

namespace network {
class SharedURLLoaderFactory;
}  // namespace network

namespace crescent {

// A page that is hidden everywhere for this long is hidden for good: its programs are stopped.
inline constexpr base::TimeDelta kHiddenPageGrace = base::Seconds(5);
// What mods send reaches an open page this long after the first of it: at most four times a second.
inline constexpr base::TimeDelta kModNewsDelay = base::Milliseconds(250);
// The bytes of fetched answers that may wait to be read, all of them together. One that does not fit is loaded again a moment later.
inline constexpr size_t kMaxParsingBytes = 8 * 1024 * 1024;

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
  // What the person allowed the page `page` to load from (FetchSource: hosts, and "secret:NAME"); SetAllowedHosts with none forgets the page.
  virtual std::set<std::string> AllowedHosts(const std::string& page) = 0;
  virtual std::vector<std::string> AllowedPages() = 0;  // those with an OK
  virtual void SetAllowedHosts(const std::string& page, const std::set<std::string>& hosts) = 0;
  // The Profile's network; null when there is none to use.
  // `changed` runs whenever a consent of any page changes, also one made or taken back in another Profile.
  virtual void WatchAllowed(base::RepeatingClosure changed) = 0;
  // The hosts whose history the person let the page `page` read, in byte order; SetAllowedHistory with none forgets the page. This Profile's.
  virtual std::vector<std::string> AllowedHistory(const std::string& page) = 0;
  virtual void SetAllowedHistory(const std::string& page, const std::vector<std::string>& hosts) = 0;
  virtual std::vector<std::string> AllowedHistoryPages() = 0;
  // This Profile's history; null when there is none. Lives as long as the host.
  virtual HistorySource* History() = 0;
  virtual scoped_refptr<network::SharedURLLoaderFactory> LoaderFactory() = 0;
  // Where the value of a calendar's {secret:NAME} comes from; null when there are no secrets here.
  virtual SecretSource Secrets() = 0;
  // `changed` runs with the name of a secret that was added, replaced or removed, or with none when all may be different.
  virtual void WatchSecrets(base::RepeatingCallback<void(const std::string&)> changed) = 0;
};

struct ComparedSection;

class PagesService : public base::SupportsUserData::Data {
 public:
  explicit PagesService(std::unique_ptr<PagesHost> host);
  PagesService(const PagesService&) = delete;
  PagesService& operator=(const PagesService&) = delete;
  ~PagesService() override;

  // Reads pages/ again. The first read is the caller's to ask for.
  void Reload();
  bool loaded() const { return loaded_; }
  // What pages/ held at the last read (empty before it). The start page slot reads which pages there are.
  const PagesSnapshot& snapshot() const { return snapshot_->data; }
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

  // ---- What a page fetches ----

  // The person allowed the page to load. `hosts` are those the page named to them, and must be exactly those it fetches from now: else nothing is recorded and the
  // answer is false. Only the page's own handler calls this, after it saw the person's click.
  bool Allow(const std::string& page, const std::set<std::string>& hosts);
  // Takes the OK back: what was loaded for the page is dropped and its requests are ended.
  void Revoke(const std::string& page);

  // ---- History (`unwatched`) ----

  // The person let the page read the history of `hosts`, which must be exactly those its `unwatched` sections read now: else nothing is recorded and the answer is
  // false. Only the page's own handler calls this, after it saw the person's click.
  bool AllowHistory(const std::string& page, const std::vector<std::string>& hosts);
  // Takes it back: what was worked out from the history is dropped, and a question on its way is not listened to.
  void RevokeHistory(const std::string& page);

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
  size_t kept_for_testing() const { return fetch_ ? fetch_->kept_for_testing() : 0; }
  size_t& parsing_bytes_for_testing() { return parsing_bytes_; }

 private:
  // One query of the history, shared by every section that reads the same sites.
  struct HistoryQuery {
    HistoryQuery();
    ~HistoryQuery();
    uint64_t id = 0;
    std::vector<std::string> left;  // the sites not yet asked
    std::vector<HistoryVisit> visits;
    std::set<std::string> waiting;  // "<page>/<section>"
    base::CancelableTaskTracker tracker;
  };
  struct Runtime {
    Runtime();
    ~Runtime();
    config::PageSection definition;
    SectionState state;
    uint64_t token = 0;  // says which Runtime an answer is for
    uint64_t run = 0;    // the runner's number while a script runs, else 0
    bool running = false;
    base::TimeTicks ran;      // when the last run or load was asked; null to run at once
    uint64_t ask = 0;         // the fetcher's number while a load is out, else 0
    std::string discovered;   // the feed a web page at the section's address named; empty until one did
    uint64_t comparison = 0;  // says which comparison with the history an answer is for; 0 when none is out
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
  void RunSection(const std::string& page, const config::PageSection& section, Runtime& runtime);
  void Load(const std::string& key, Runtime& runtime);
  void Loaded(const std::string& key, uint64_t token, PageAnswer answer);
  void Parsed(const std::string& key, uint64_t token, size_t bytes, ParsedSection parsed);
  // Whether the person's consent covers what this section loads: its own host, and that of the feed its page named.
  bool Consented(const std::string& page, const Runtime& runtime) const;
  // Whether the person's agreement to read the history stands for the page as it reads now.
  bool HistoryStands(const std::string& page) const;
  // Forgets what was allowed to pages that were removed, and the history agreements of pages that read cleanly and no longer read exactly those hosts.
  void PruneAgreements();
  // Compares the loaded entries of an `unwatched` section with the history, host by host, if it may.
  void Compare(const std::string& key, Runtime& runtime);
  // Compares again what every shown `unwatched` section of `page` has, or of every page for an empty name.
  void CompareShown(const std::string& page);
  // Whether history may be read for `page` now: it is shown and the agreement stands. Looked at before every question and before an answer is taken.
  bool HistoryWanted(const std::string& page) const;
  // The next question of the query for `sites`, or, after the last, the comparison on the worker sequence.
  void AskHistory(const std::vector<std::string>& sites);
  void Heard(const std::vector<std::string>& sites, uint64_t query, const std::string& site, std::vector<HistoryVisit> visits);
  void Compared(std::vector<ComparedSection> sections);
  // Lets go of the sections that no longer want an answer, and cancels a query that no section waits for.
  void CancelUnwanted();
  void HistoryDeleted();
  void DropComparison(Runtime& runtime);
  // The one question before any request: is the page open (hidden for less than kHiddenPageGrace counts), does it read, and does the consent stand? Static, so that
  // it can answer "no" for a service that is gone.
  static bool Wanted(base::WeakPtr<PagesService> service, const std::string& key, uint64_t token);
  // A load that was stopped before it answered: asked again a minute after it was asked.
  void Unloaded(Runtime& runtime);
  void ConsentChanged();
  // What was loaded with the secret `name`, or failed for want of it, is dropped and asked again. An empty name: with any.
  void SecretChanged(const std::string& name);
  SectionState StateOf(const std::string& page, const config::PageSection& section) const;
  void Changed();

  std::unique_ptr<PagesHost> host_;
  std::map<std::vector<std::string>, std::unique_ptr<HistoryQuery>> queries_;  // by the sites read; ends before the host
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
  std::unique_ptr<PagesFetch> fetch_;  // made at the first load
  base::CallbackListSubscription deletions_;  // of the history; ends before the host
  size_t parsing_bytes_ = 0;           // of the answers now waiting to be read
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
