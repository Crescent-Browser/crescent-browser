// Copyright 2026 Crescent Authors. MIT License.
// The programs of the sidebar's lines (a `[widget.<id>]` of layout.toml with `exec`): one ScriptWidgets for the browser, whatever the number of windows and Profiles. When a
// program is due, what a failure does and what a line says are the core's (native/core/config/script_widgets.h, ScriptWidgetSource). This asks the windows which slots they
// show, starts what is due with the one runner (script_runner.h, ScriptKind::kWidget), and tells the windows when a line changed. The view is sidebar_widgets.cc.
//
// It follows layout.toml with the mode that is on, local/layout.toml, local/paths.toml, Run my programs and the person's secrets. It looks at what is due when one of them
// changes, when a window starts to show a sidebar, when a run ends, and when the next one is due (every five seconds at the least), and has no timer while there is no
// program to run. Nothing of what a program prints is written to the disk.
//
// What it needs of the browser is behind ScriptWidgetsPlatform, so script_widgets_smoke.cc fakes the runner and the clock. All of it is on the UI thread.
#ifndef CRESCENT_SCRIPT_WIDGETS_H_
#define CRESCENT_SCRIPT_WIDGETS_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/timer/timer.h"
#include "crescent/script_runner.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/layout_map.h>
#include <native/core/config/program_status.h>
#include <native/core/config/script_widgets.h>

namespace crescent {

class ConfigService;

// What the widgets need of the browser. The real one is in script_widgets.cc.
class ScriptWidgetsPlatform {
 public:
  virtual ~ScriptWidgetsPlatform();
  // The service whose files the widgets follow from now on; null: none (Detach).
  virtual void SetService(ConfigService* service) = 0;
  // layout.toml with the mode that is on (ConfigService::layout_resolved), or null before the first load.
  virtual const config::LayoutResolved* Layout() = 0;
  // What a program's path is filled with: the home folder, the config folder and local/paths.toml.
  virtual config::CommandContext Places() = 0;
  // Why programs cannot run now (config::ProgramStartRefusal), or empty.
  virtual std::string ProgramsRefusal() = 0;
  // Where `file`, which declares a widget, is: in the config folder. Empty when there is none.
  virtual base::FilePath DeclaredIn(const std::string& file) = 0;
  // ScriptRunner::Run, Cancel and CancelUnlessStarted. `done` is not run before Run returns.
  virtual uint64_t Run(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) = 0;
  virtual void Cancel(uint64_t run) = 0;
  virtual void CancelUnlessStarted(uint64_t run) = 0;
  // The widgets' part of `programs` in config-status.json.
  virtual void Declare(std::vector<config::ProgramEntry> programs) = 0;
  virtual config::WidgetClock Now() = 0;
  // The time, as a person reads it.
  virtual std::string ClockText() = 0;
};

class ScriptWidgets {
 public:
  // The browser's one. Tests make their own.
  static ScriptWidgets& Get();
  explicit ScriptWidgets(std::unique_ptr<ScriptWidgetsPlatform> platform);
  ScriptWidgets(const ScriptWidgets&) = delete;
  ScriptWidgets& operator=(const ScriptWidgets&) = delete;
  ~ScriptWidgets();

  // Follows `service` from now on; Detach stops what runs and forgets every line.
  void Attach(ConfigService* service);
  void Detach(ConfigService* service);

  // A place that may show lines: `ask` marks the slots it shows now (config::PlaceShowsWidgets). It counts until the subscription goes.
  base::CallbackListSubscription AddPlace(base::RepeatingCallback<void(config::WidgetSlotsShown*)> ask);
  // Run when a line reads differently, came or went.
  base::CallbackListSubscription OnChanged(base::RepeatingClosure callback);
  // The lines as they are now.
  const config::WidgetSource& source() const { return source_; }

  // A place shows a slot it did not, or shows one no more, or Run my programs was switched: looks at what is due, soon (a task of its own; many calls are one look).
  void LookSoon();
  // layout.toml, its mode or local/paths.toml may have changed.
  void FilesChanged();
  // The secret `name` was added, replaced or removed, or (empty) any of them may have been.
  void SecretChanged(const std::string& name);

 private:
  void Look();
  void Start(const std::string& id);
  void Ended(uint64_t token, std::optional<uint64_t> secrets, ScriptResult result);
  void Cancel(const std::vector<uint64_t>& tokens);
  void Declare(const std::string& refusal);

  std::unique_ptr<ScriptWidgetsPlatform> platform_;
  config::ScriptWidgetSource source_;
  std::map<uint64_t, uint64_t> runs_;  // the runner's number of each run that goes, by the source's token
  std::optional<std::vector<config::ProgramEntry>> declared_;
  base::RepeatingCallbackList<void(config::WidgetSlotsShown*)> places_;
  base::RepeatingClosureList changed_;
  base::OneShotTimer timer_;
  bool look_posted_ = false;
  raw_ptr<ConfigService> service_ = nullptr;
  base::CallbackListSubscription files_changed_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ScriptWidgets> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_SCRIPT_WIDGETS_H_
