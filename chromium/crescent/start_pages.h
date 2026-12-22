// Copyright 2026 Crescent Authors. MIT License.
// The start page slot of a regular Profile (v0.2 step 7, row 21): reads and parses pages.toml off the UI thread and keeps the last good one, and answers at once which
// address a new tab gets (start_slot.h). Nothing is read, waited for or run when a tab is opened. UI thread; a Private or Guest window has none of this.
#ifndef CRESCENT_START_PAGES_H_
#define CRESCENT_START_PAGES_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/functional/function_ref.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include <native/core/config/loader.h>
#include <native/core/config/pages_schedule.h>
#include "crescent/start_slot.h"
#include "url/gurl.h"

namespace base {
class FilePath;
}

namespace crescent {

// The longest the answer waits for pages/ and the mods after the slot is made. After it, what is not there yet is passed over.
inline constexpr base::TimeDelta kReadyDeadline = base::Seconds(5);

// What the service asks of the browser. The smoke has a stand-in.
class StartPagesHost {
 public:
  virtual ~StartPagesHost() = default;
  // Empty in safe mode.
  virtual base::FilePath ConfigFolder() = 0;
  virtual bool SafeMode() = 0;
  // Asks for pages/ to be read; `done` runs once it has been, now when it has.
  virtual void WhenPagesLoaded(base::OnceClosure done) = 0;
  virtual bool PagesLoaded() = 0;
  virtual std::vector<SlotPage> Pages() = 0;
  virtual ModStartAddresses Mods() = 0;
  virtual std::map<std::string, std::string> ModReasons() = 0;
  // Whether the mods that are on have been loaded as far as they will be.
  virtual bool ModsSettled() = 0;
  virtual int64_t Now() = 0;
  // The files have been read: fill the tabs that waited (TakeFill says which and with what).
  virtual void FillWaitingTabs() = 0;
  // config-status.json.
  virtual void Publish(config::PagesScheduleStatus status) = 0;
};

// The zones of the system's time zone database. An empty name is the computer's own zone.
bool IcuKnowsZone(const std::string& name);
config::ZoneRules IcuZoneRules(const std::string& name, int64_t now);

class StartPages : public base::SupportsUserData::Data {
 public:
  // `secret` is this Profile's, for the mark (start_slot.h).
  StartPages(std::unique_ptr<StartPagesHost> host, std::string secret);
  StartPages(const StartPages&) = delete;
  StartPages& operator=(const StartPages&) = delete;
  ~StartPages() override;

  // Reads pages.toml again. The first read is the caller's to ask for.
  void Reload();
  // Something that the answer depends on may have changed (pages/ read again, a mod loaded or left).
  void Poke();
  // The address a new tab loads now: a page or a mod's page with the mark, or, before the files are read, the empty page saying that it waits; empty (GURL()) is the plain
  // empty page. `launching`: startup is opening this tab. Never reads a file.
  GURL UrlFor(bool launching);
  // For a tab whose document is `address`: what to load in it, once for each navigation that waited. None when this is not such a tab or the files are not read yet; an
  // empty GURL when the tab stays as it is.
  std::optional<GURL> TakeFill(const GURL& address);
  // While `load` runs, a new tab gets `address`.
  void FillWith(const GURL& address, base::FunctionRef<void()> load);
  // Settings > Pages.
  PagesSettings Settings();
  // `changed` runs after anything Settings shows may be different.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed);
  bool read() const { return read_; }
  bool ready() const { return ready_; }
  const std::string& secret() const { return secret_; }
  base::WeakPtr<StartPages> AsWeakPtr();

 private:
  struct File;
  void Read(std::unique_ptr<File> file);
  static std::unique_ptr<File> ReadFile(base::FilePath config_folder);
  // Ready when the file has been read and what it names has had a chance to load, or the deadline has passed.
  void Settle();
  void Expire();
  // What can be shown now, kept so that a new tab copies and looks at nothing.
  void Look();
  SlotFacts Facts();
  GURL Answer(bool launching);
  void Publish();

  std::unique_ptr<StartPagesHost> host_;
  const std::string secret_;
  scoped_refptr<base::SequencedTaskRunner> files_;
  config::PagesSchedule schedule_;  // the last good one
  // The schedule's zone, made where the file is parsed; null for the computer's own, which is asked each time so that it follows the computer.
  std::unique_ptr<File> zone_;
  std::string error_;               // why the file as it is now was not taken
  ModStartAddresses mods_;          // Look
  std::vector<std::string> unavailable_;
  bool read_ = false;
  bool reading_ = false;
  bool read_again_ = false;
  bool ready_ = false;
  bool expired_ = false;
  base::OneShotTimer deadline_;
  int waits_ = 0;
  std::map<int, bool> waiting_;  // the navigations that got the empty page before `ready_`: by number, whether startup opened them
  GURL filling_;                 // FillWith
  base::RepeatingClosureList changed_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<StartPages> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_START_PAGES_H_
