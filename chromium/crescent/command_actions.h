// Copyright 2026 Crescent Authors. MIT License.
// Runs the entries of commands.jsonc and local/commands.jsonc that act: `open`, `steps` and `run` (docs/plans/v0.2/files-and-rules.md, "Commands that act"; PR 3.4). The command bar and a key
// both end here (command_bar.cc: RunCommandEntry), and so does a step that names another entry.
//
// A row chosen in a provider's list comes here too, with the row (CommandRunRequest::row). The provider's Return action then runs as an entry of its own kind
// (config::ProviderReturnEntry), under every rule below, with {value}, {label} and {query} filled from the row.
//
// What this file holds is the runner of the steps, with no window in it: everything that touches a browser window, a tab, a Space or the disk goes through
// CommandActionsHost, which command_bar.cc implements for a real window and command_actions_smoke.cc fakes. So the order of the steps, what stops a chain, the time
// limit and the notices are tested without a browser.
//
// An entry is run as a list of steps (a `url`, `open` or `run` entry is a list of one):
//   * a registry command or an action (split.add_left, welcome.open, guide.open): the host runs it;
//   * an `open`: a page (the host opens it as `in` and `space` say) or a path (FillOpenPath, then the system opens it; a path that would start a program, LookAtCommandPath,
//     only while Run my programs is on, in a normal window, and when the ownership rules of a program hold for it (config::OpenedProgramSkipReason, which looks at fewer
//     folders for an app in a system app folder) and for the file that declared it. A Finder alias is held to them for what it points at, and a location file may
//     only name a web page or a mail address. A chain's paths are all looked at before its first step: one that would be refused refuses the chain, so nothing of it has
//     run;
//   * a `run`: ScriptRunner starts the program. The arguments are filled and checked (config::FillRunArguments) when the step runs, against the tab as it is then, and the
//     time limit is the entry's `timeout` (a run step has the command's own);
//   * a wait of 50 to 5,000 ms.
// Every next step is a posted task, so the window settles between steps. A step that fails stops the chain; nothing is undone. An entry's `sites` hold here too: a chain's
// when it starts, and a `url`, `open` or `run` entry's when it runs, on its own or as a step. A window that has gone or is closing ends its chain with no notice. A step marked `optional` that fails is
// logged and the chain goes on. A run step with `wait: false` is started and not waited for; if it fails later, a notice says so (unless `notify` is "never"). The whole
// chain stops after 120 seconds, and so does the program it is waiting for. One chain runs in a window at a time: asking for a second says so.
//
// Notices (unless `notify` is "never" for a run or a chain): "Standup stopped at step 4: scripts/standup-notes exited with 1", "Standup: scripts/note exited with 1" for a
// run, "Standup: not opened, turn on Run my programs: /Applications/Tool.app" for a path (the reason first, long paths shortened), and "Standup: done" after a success
// when `notify` is "always". A request that is refused before anything starts (a private window, programs that are off, a place that
// is not on this computer, a chain that is still running) always says why. What a program printed is not shown in a notice; it goes to the log.
//
// All of it runs on the UI thread.
#ifndef CRESCENT_COMMAND_ACTIONS_H_
#define CRESCENT_COMMAND_ACTIONS_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "crescent/command_bar_rank.h"
#include "crescent/command_bar_scope.h"
#include "crescent/script_runner.h"
#include "url/gurl.h"
#include <native/core/config/commands_map.h>

class BrowserWindowInterface;

namespace crescent {

// How long a chain may run before it is stopped, the program it waits for with it.
inline constexpr base::TimeDelta kCommandChainLimit = base::Seconds(120);

// What the runner needs to know about the window an entry runs in, read again at each step.
struct CommandWindowFacts {
  bool alive = true;           // false once the window is gone or is closing: the chain ends without a notice
  bool private_window = false;  // a private or guest window (0.7)
  GURL page;                    // the address of the tab that is active now (any scheme; CommandPageURL is applied to it)
  std::string title;            // that tab's title
  std::string space;            // the name of the Space the window shows; empty when it has none
};

// What the host is asked to open. Exactly one of `url` and `path` is set.
struct CommandOpenRequest {
  GURL url;
  std::string path;  // the full path of a file or folder, already filled and checked (config::FillOpenPath)
  std::string file = config::kCommandsFileName;  // the file that declares the entry the path is written in (config::CommandFileOf)
  config::OpenIn in = config::OpenIn::kTab;
  bool in_set = false;  // a written `in` wins over the bar's Cmd and Shift choice
  std::string space;    // a Space's name as written; empty: none
  CommandBarDestination destination = CommandBarDestination::kDefault;  // the bar's choice; kDefault from a key and in a chain
  // The step before this one ran a command of the registry, so the tab that command made (a split pane waiting to be filled) is the one to use. See
  // CommandActionsHost::Open.
  bool after_command = false;
};

// What the file or folder of an `open` path is. Looked at on a thread that may block.
struct CommandPathFacts {
  bool exists = false;
  bool folder = false;
  bool program = false;   // asking the system to open it would start it (config::OpensAsProgram, and on macOS what the system says it is)
  // Windows only: the path itself is a link, which is not followed there, so all of this is about the link's name while the system would open what it leads to.
  bool unfollowed_link = false;
  // What was looked at, and what is opened: the path with every link followed, and, for a Finder alias to a program, what the alias points at.
  base::FilePath real;
  // A program only: why it must not be started even with the switch on, in the words a `run` gets (the file that declares the entry, then the owner, who can write to
  // the file and the folders above it); empty when it may.
  std::string skipped;
  // A program only: a symbolic link or a Finder alias led to `real`, so a reason about that file says what is pointed at (config::PointedAtReason).
  bool pointed = false;
};
// A path to look at, and the file that declares the entry it is written in, by its name in the config folder ("local/commands.jsonc").
struct CommandPathAsked {
  base::FilePath path;
  std::string file;
};
// `file` is the file that declares the entry, by its name in `config_folder`. Both block.
CommandPathFacts LookAtCommandPath(const base::FilePath& path, const base::FilePath& config_folder, const std::string& file);
std::vector<CommandPathFacts> LookAtCommandPaths(const std::vector<CommandPathAsked>& paths, const base::FilePath& config_folder);
// Why the app bundle `app` (LookAtCommandPath's `real`) is not used although the bundle itself passed, or empty: `program`, the file it runs, and the Info.plist that
// names it have to be inside the bundle, with no link on the way, and the person's or root's, and nobody else may be able to write them or a folder on the way
// (config::AppPartSkipReason). Blocks.
std::string AppProgramRefusal(const base::FilePath& app, const base::FilePath& program);
// Why the system is not asked to open `path` (as the entry resolves it), or empty. `programs_refusal` is config::ProgramStartRefusal as it is now.
std::string CommandPathRefusal(const base::FilePath& path, const CommandPathFacts& facts, bool private_window, const std::string& programs_refusal);

class CommandActionsHost {
 public:
  virtual ~CommandActionsHost() = default;
  // The window, as a number that stays the same for it: one chain runs for each.
  virtual uint64_t WindowId() const = 0;
  virtual CommandWindowFacts Facts() const = 0;
  // The entries of commands.jsonc as they are now (a step is looked up in them when the chain starts, and not again).
  virtual const std::vector<config::CommandEntry>& Entries() const = 0;
  // The places a path and a program are filled with (config::CommandContext): the folders of this computer, the config folder and local/paths.toml.
  virtual config::CommandContext Places() const = 0;
  // Where `file`, which declares a program (config::CommandFileOf), is: in the config folder. Empty when there is none.
  virtual base::FilePath DeclaredIn(const std::string& file) const = 0;
  // Why programs cannot run now (config::ProgramStartRefusal), or empty.
  virtual std::string ProgramsRefusal() const = 0;
  // Runs a command of the registry. Returns empty when it ran, else the words that follow its id in the notice ("is not available now": "split.create is not available
  // now"). The host remembers a tab the command made, for the open that follows (CommandOpenRequest::after_command).
  virtual std::string RunCommand(const std::string& id) = 0;
  // A `mode` step: turns the mode `id` on, or with "off" turns the one that is on off. Returns empty when that is how things are now, else why not.
  virtual std::string SwitchMode(const std::string& id) = 0;
  // Opens a page or a path and tells `done` when that is over: empty when it opened, else why it did not. A path is opened by the system, which can take a while (a folder
  // that is on a disk that sleeps), so the answer may come later; a page is opened and answered at once. With `after_command` the host fills the tab the last command made,
  // when there is one and it is still empty, and opens a new tab only when there is not: after split.create the pane that command made is the page's place.
  virtual void Open(const CommandOpenRequest& request, base::OnceCallback<void(std::string)> done) = 0;
  // LookAtCommandPaths off this thread: the facts, in the order of the paths. Asked once, before the first step of a chain that opens paths.
  virtual void LookAtPaths(std::vector<CommandPathAsked> paths, base::OnceCallback<void(std::vector<CommandPathFacts>)> done) = 0;
  // Starts a program and tells how it ended, as ScriptRunner::Run does; returns its number for CancelProgram.
  virtual uint64_t RunProgram(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) = 0;
  virtual void CancelProgram(uint64_t run) = 0;
  virtual void ShowNotice(const std::u16string& text) = 0;
};

struct CommandRunRequest {
  config::CommandEntry entry;  // a copy: the file may change while a chain runs
  std::u16string text;         // what was typed after the alias
  CommandBarDestination destination = CommandBarDestination::kDefault;
  std::optional<config::ProviderChoice> row;  // a provider entry only: the row chosen in its list; `text` is then the row's query
};

// How a run that started ended. `step` is the 1-based step that stopped a chain, 0 otherwise.
struct CommandRunOutcome {
  bool ok = false;
  size_t step = 0;
  std::string reason;
};

// Every notice and refusal below is made from these, so the smoke and the manual say the same words.
std::string CommandStoppedText(const std::string& title, size_t step, const std::string& reason);
std::string CommandFailedText(const std::string& title, const std::string& reason);
std::string CommandNotOfferedText(const std::string& title);  // "Standup is not offered in a private window"

// Runs an entry of commands.jsonc in this window: the bar and a key both end here. Defined in command_bar.cc, which knows the window; returns empty when the entry started,
// else the sentence that refused it (a notice has been shown). `text` is what was typed after the alias; `destination` is the bar's Cmd and Shift choice. `row` is the row
// chosen in a provider's list.
std::string RunCommandEntry(BrowserWindowInterface* browser, const config::CommandEntry& entry, std::u16string_view text,
                            CommandBarDestination destination = CommandBarDestination::kDefault, std::optional<config::ProviderChoice> row = std::nullopt);

class CommandActions {
 public:
  static CommandActions& Get();
  CommandActions();
  ~CommandActions();
  CommandActions(const CommandActions&) = delete;
  CommandActions& operator=(const CommandActions&) = delete;

  // Runs the entry. Returns empty when it was started: `done` (when set) is then run once, after the last step, and it may run before this returns for an entry with nothing
  // to wait for. A chain that opens paths is started too: when one of them is refused, that is told by `done` and a notice, and no step runs. Returns the sentence that
  // refused it otherwise; the notice has been shown, `done` is not run.
  std::string Run(std::shared_ptr<CommandActionsHost> host, CommandRunRequest request, base::OnceCallback<void(CommandRunOutcome)> done = base::OnceCallback<void(CommandRunOutcome)>());

  // How many runs have not ended.
  size_t running_for_testing() const { return jobs_.size(); }
  // Stops every run: a program waited for is cancelled, no notice is shown, `done` is not run. For the smoke: a browser that quits does not need it (its windows are
  // closing, so a chain says nothing; ScriptRunner::Quit stops the programs; and no posted step runs once the message loop has ended).
  void CancelAll();

 private:
  struct Step {
    enum class Kind { kCommand, kOpen, kRun, kWait, kMode };
    Kind kind = Kind::kCommand;
    bool optional = false;
    std::string command;  // kCommand: the registry id
    std::string mode;     // kMode: the mode, or "off"
    std::string id;       // kRun: the entry the program is declared in (the chain's, or the entry the step names); the id its runs are reported under
    std::string file = config::kCommandsFileName;  // kRun or kOpen: the file that entry is declared in
    config::OpenSpec open;
    std::vector<std::string> sites;  // kOpen or kRun made from an entry: where that entry is offered
    std::vector<std::string> argv;   // kRun
    std::vector<std::string> secrets;  // kRun: of the entry the program is written in
    int timeout_s = 0;
    bool wait = true;
    int wait_ms = 0;
  };
  struct Job {
    uint64_t id = 0;
    std::shared_ptr<CommandActionsHost> host;
    config::CommandEntry entry;
    std::u16string text;
    std::optional<config::ProviderChoice> row;
    CommandBarDestination destination = CommandBarDestination::kDefault;
    bool chain = false;  // a `steps` entry: the one-chain-at-a-time rule, the 120 seconds and "stopped at step N" are its
    std::vector<Step> steps;
    size_t index = 0;
    bool after_command = false;  // the step that ran last was a command of the registry
    uint64_t running = 0;        // the program the chain waits for; 0: none
    bool awaiting = false;       // the step that runs now tells when it is over (a program that is waited for, an open)
    base::TimeTicks started;
    base::OnceCallback<void(CommandRunOutcome)> done;
  };

  static bool ResolveSteps(const config::CommandEntry& entry, const std::vector<config::CommandEntry>& entries, std::vector<Step>* steps, std::string* problem);
  static Step StepOfEntry(const config::CommandEntry& entry);
  // The paths of a chain have been looked at: the chain is refused, or its first step runs. `numbers` are the steps the paths belong to.
  void PathsLooked(uint64_t id, std::vector<size_t> numbers, std::vector<base::FilePath> paths, std::vector<CommandPathFacts> facts);
  void PathsChecked(uint64_t id, std::vector<size_t> numbers, std::vector<base::FilePath> paths, std::vector<CommandPathFacts> facts);
  Job* Find(uint64_t id);
  void Next(uint64_t id);
  void StepDone(uint64_t id, std::string reason);
  // What a step that was waited for tells (a program, an open). It is always taken on a task of its own: a host that answers at once cannot make a step end inside the
  // call that started it.
  void ProgramEnded(uint64_t id, std::string label, ScriptResult result);
  void StepEnded(uint64_t id, std::string reason);
  void StepResult(uint64_t id, std::string reason);
  void Deadline(uint64_t id);
  // `refused`: nothing of the chain has run. A refusal before anything starts always says why, whatever `notify` says.
  void Finish(uint64_t id, CommandRunOutcome outcome, bool refused = false);
  std::string DoProgram(Job& job, const Step& step);
  std::string DoOpen(Job& job, const Step& step);
  std::string OpenAndWait(Job& job, const CommandOpenRequest& request);
  bool Busy(uint64_t window, std::string* title) const;

  uint64_t last_job_ = 0;
  std::map<uint64_t, Job> jobs_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<CommandActions> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_COMMAND_ACTIONS_H_
