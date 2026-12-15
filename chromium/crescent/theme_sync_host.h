// Copyright 2026 Crescent Authors. MIT License.
// Opt-in theme sync in the browser (issue #281, item 4): looks at the themes folder and the vault, runs the plan (native/core/sync/theme_sync.h), writes the
// files (theme_sync_files.h), sends the commands and keeps the memory (theme_host.h). It knows nothing of how this computer reaches the vault: theme_sync_browser.cc
// says that for the browser, and theme_sync_smoke.cc for a test. Lives on the UI sequence; the files are read and written on `file_runner`.
#ifndef CRESCENT_THEME_SYNC_HOST_H_
#define CRESCENT_THEME_SYNC_HOST_H_

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include <native/core/sync/theme_host.h>

namespace crescent {

struct ThemeSyncPass;  // what one pass carries to the file sequence and back (theme_sync_host.cc)

class ThemeSyncHost {
 public:
  // How often the folder and the vault are looked at while sync is on, when nothing else asks for it (Look: the browser asks when the config folder's watcher
  // sees a change). While it is off nothing runs by itself.
  static constexpr base::TimeDelta kLookEvery = base::Seconds(30);
  // How soon after a command the Hub took.
  static constexpr base::TimeDelta kLookAfterCommand = base::Seconds(1);
  // A pass that has had no answer for this long is given up.
  static constexpr base::TimeDelta kPassTimeout = base::Minutes(2);

  // Where this computer stands. Asked before each look and again before each change.
  struct Place {
    bool on = false;         // the [sync] themes switch
    bool available = false;  // a personal Hub runs here, or this computer has joined one, and this run may write the config folder
    bool held = false;       // the Hub is being moved: nothing is read, written or sent
  };
  // `done` gets the sync core's answer to `action` ("status", "themeRecords" or "command"), or "" when it could not be asked. It must not be run inside Run.
  using Call = base::RepeatingCallback<void(const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done)>;

  struct Options {
    base::RepeatingCallback<Place()> place;
    Call call;
    scoped_refptr<base::SequencedTaskRunner> file_runner;
    base::FilePath config_folder;
    base::FilePath defaults_folder;  // the shipped themes, which a theme may be based on
    base::FilePath memory_file;
    base::RepeatingClosure wrote_themes;  // the themes folder was changed by sync; may be null
  };

  struct View {
    bool on = false;
    bool available = false;
    sync::ThemeStandings standings;       // what to say of each theme
    std::vector<std::string> ask_delete;  // themes whose deletion waits for the person's answer
    std::string problem;                  // why nothing can be synced, in plain words
    bool operator==(const View&) const = default;
  };

  explicit ThemeSyncHost(Options options);
  ThemeSyncHost(const ThemeSyncHost&) = delete;
  ThemeSyncHost& operator=(const ThemeSyncHost&) = delete;
  ~ThemeSyncHost();

  // Looks now, and from then on while sync is on.
  void Start();
  // Something may have changed, the switch included: looks now, or as soon as the pass under way is over. The switch must be told of at once (it is remembered
  // that sync was off, also if it is on again before a pass has seen it).
  void Look();
  // The person's answers to the question about deleting.
  void DeleteEverywhere(std::vector<std::string> ids);
  // "Delete everywhere" for the themes the question names now, however many it names when the button is pressed.
  base::RepeatingClosure DeleteEverywhereAnswer();
  void BringBack();

  const View& view() const { return view_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);
  bool busy() const { return busy_; }

 private:
  void TurnOff(const Place& place);
  void OnTurnedOff(std::unique_ptr<ThemeSyncPass> pass);
  void OnStatus(int run, std::string answer);
  void OnRecords(int run, std::string answer);
  void OnPlanned(std::unique_ptr<ThemeSyncPass> pass);
  void RunCommands(std::unique_ptr<ThemeSyncPass> pass);
  void OnCommand(std::unique_ptr<ThemeSyncPass> pass, std::string answer);
  void Save(std::unique_ptr<ThemeSyncPass> pass);
  void OnSaved(std::unique_ptr<ThemeSyncPass> pass);
  std::unique_ptr<ThemeSyncPass> NewPass();
  void End();
  bool Stopped() const;
  void Show(View view);

  Options options_;
  View view_;
  base::RepeatingClosureList subscribers_;
  // Kept between passes; a pass takes copies to the file sequence and gives them back.
  sync::ThemeMemory memory_;
  sync::ThemeMemory saved_;  // as it is on disk
  bool loaded_ = false;
  sync::ThemeQuietTime quiet_;
  sync::ThemeRetries retries_;
  // How often sync was seen off, and how much of that a finished pass has taken into account: the next one must not delete anything (TurnOffThemeMemory).
  int offs_ = 0;
  int offs_applied_ = 0;
  // The person's answer, until a pass has taken it.
  std::set<std::string> confirm_;
  bool refuse_ = false;
  bool busy_ = false;
  bool again_ = false;
  int run_ = 0;  // answers of a pass given up are not heard
  std::string vault_, device_;
  base::TimeTicks started_;
  base::RepeatingTimer timer_;
  base::OneShotTimer soon_;  // after a command the Hub took
  base::OneShotTimer due_;   // when a quiet time or a retry ends
  base::WeakPtrFactory<ThemeSyncHost> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_THEME_SYNC_HOST_H_
