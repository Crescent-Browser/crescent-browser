// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/safe_mode.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/metrics/histogram_base.h"
#include "base/metrics/histogram_samples.h"
#include "base/metrics/statistics_recorder.h"
#include "base/no_destructor.h"
#include "base/strings/cstring_view.h"
#include "base/strings/string_number_conversions.h"
#include "base/synchronization/lock.h"
#include "base/task/thread_pool.h"
#include "base/thread_annotations.h"
#include "base/threading/platform_thread.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"

namespace crescent {

namespace {

std::string& MarkerPath() {
  static base::NoDestructor<std::string> path;
  return *path;
}

base::TimeDelta& ResetDelay() {
  static base::TimeDelta delay = base::Seconds(config::kSafeModeResetSeconds);
  return delay;
}

base::OneShotTimer& ResetTimer() {
  static base::NoDestructor<base::OneShotTimer> timer;
  return *timer;
}

std::optional<bool>& OptionOverride() {
  static std::optional<bool> held;
  return held;
}

SafeModeSession& Session() {
  static base::NoDestructor<SafeModeSession> session;
  return *session;
}

bool WriteMarker(const std::string& path, int count) {
  if (path.empty()) return true;
  if (config::WriteStartMarker(path, count)) return true;
  LOG(WARNING) << "Crescent safe mode: " << config::kStartStateFileName << " could not be written";
  return false;
}

// The marker file has two writers: the UI thread (a start, a clean quit) and a background task (the timer's reset, which is flushed to disk and so does not
// belong on the UI thread). One lock covers every write: two writers at once would share the one temporary name the file is replaced through.
// The lock alone does not order them: a reset still queued at a clean quit could run after it, and after the next browser has written its own count (the
// process singleton is released before the thread pool is drained). So each start and each clean quit begins a new run, and a reset writes only for the run
// it was made in.
class MarkerWriter {
 public:
  // A start's count. Written before it returns (the file is flushed); returns the run the start's timer belongs to.
  int Start(const std::string& path, int count) {
    base::AutoLock lock(lock_);
    ++run_;
    WriteMarker(path, count);
    return run_;
  }
  // A clean quit: 0, and every reset still queued is for a run that has ended.
  void End(const std::string& path) {
    base::AutoLock lock(lock_);
    ++run_;
    WriteMarker(path, 0);
  }
  // The timer's reset, on a background thread. Nothing is written once its run has ended.
  void ResetInBackground(const std::string& path, int run) {
    base::AutoLock lock(lock_);
    if (run != run_) return;
    reset_thread_ = base::PlatformThread::CurrentId();
    WriteMarker(path, 0);
  }
  base::PlatformThreadId ResetThread() {
    base::AutoLock lock(lock_);
    return reset_thread_;
  }

 private:
  base::Lock lock_;
  base::PlatformThreadId reset_thread_ GUARDED_BY(lock_) = base::kInvalidThreadId;
  int run_ GUARDED_BY(lock_) = 0;
};

MarkerWriter& Writer() {
  static base::NoDestructor<MarkerWriter> writer;
  return *writer;
}

// The run this process's start began (MarkerWriter::Start); the timer's reset is made for it.
int& MarkerRun() {
  static int run = 0;
  return run;
}

// Restart Normally, asked for and not yet carried out (RequestNormalRestart).
struct NormalRestart {
  bool requested = false;
  std::string restart_pref;   // Chromium's restart-last-session preference: set by chrome::AttemptRestart, cleared when the restart is cancelled
  PrefChangeRegistrar watcher;
};

NormalRestart& Restart() {
  static base::NoDestructor<NormalRestart> restart;
  return *restart;
}

void OnRestartPreferenceChanged() {
  NormalRestart& restart = Restart();
  const PrefService* prefs = restart.watcher.prefs();
  // Cleared: the restart was cancelled, so nothing that was asked for is going to happen.
  if (prefs && !prefs->GetBoolean(restart.restart_pref)) CancelNormalRestart();
}

// The command line a restart is started from (Chromium copies it): ordinary, and once.
void MakeCommandLineOrdinary() {
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  command_line->RemoveSwitch(kSafeModeSwitch);
  command_line->RemoveSwitch(kSafeModeEarlyExitsSwitch);
  command_line->RemoveSwitch(kNormalRestartSwitch);
  command_line->AppendSwitch(kNormalRestartSwitch);
}

std::string PathText(const base::FilePath& path) { return path.AsUTF8Unsafe(); }

bool VariableIsOne(base::Environment* environment, base::cstring_view name) {
  const std::optional<std::string> value = environment->GetVar(name);
  return value.has_value() && *value == "1";
}

bool ForcedEarlyExits(int* count) {
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->HasSwitch(kSafeModeEarlyExitsSwitch)) return false;
  int parsed = 0;
  if (!base::StringToInt(command_line->GetSwitchValueASCII(kSafeModeEarlyExitsSwitch), &parsed) || parsed < 0) return false;
  *count = parsed;
  return true;
}

bool OptionKeyHeldNow() {
  if (OptionOverride().has_value()) return *OptionOverride();
  return PlatformOptionKeyHeld();
}

bool IsCountedFolder(std::string_view name) {
  return name == "themes" || name == "hooks" || name == "scripts" || name == "modes";
}

bool Hidden(std::string_view name) { return name.empty() || name.starts_with('.'); }

// Entries are listed as they are and a link is never followed: a link that leads to another folder is one entry of this one, and its target's contents are not
// counted. (A symbolic link is reported as itself, not as what it points to.)
constexpr int ListedTypes() {
  int types = base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES;
#if BUILDFLAG(IS_POSIX)
  types |= base::FileEnumerator::SHOW_SYM_LINKS;
#endif
  return types;
}

constexpr int kMostCounted = 10000;
constexpr size_t kMostCollected = 5000;  // names kept for the list; the files the folder is read for are kept on top of this, however far into the folder they come

int CountEntries(const base::FilePath& folder) {
  int count = 0;
  base::FileEnumerator entries(folder, /*recursive=*/false, ListedTypes());
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    if (Hidden(path.BaseName().AsUTF8Unsafe())) continue;
    ++count;
    if (count >= kMostCounted) break;
  }
  return count;
}

void NoteCount(std::string_view name, int count, config::SkippedCounts* counts) {
  if (name == "themes") counts->themes = count;
  else if (name == "hooks") counts->hooks = count;
  else if (name == "scripts") counts->scripts = count;
  else if (name == "modes") counts->modes = count;
}

void ListFolder(const base::FilePath& folder, std::vector<std::string>* names, config::SkippedCounts* counts) {
  base::FileEnumerator entries(folder, /*recursive=*/false, ListedTypes());
  std::vector<std::string> found;
  size_t not_collected = 0;
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    const std::string name = path.BaseName().AsUTF8Unsafe();
    if (Hidden(name)) continue;
    // A counted folder that is a link is listed by its name, like any other link: what is on the other side is not counted. (A symbolic link already shows as
    // itself on POSIX; a junction on Windows is a folder to the enumerator, so it is asked.)
    if (IsCountedFolder(name) && entries.GetInfo().IsDirectory() && !base::IsLink(path)) {
      NoteCount(name, CountEntries(path), counts);
    } else if (config::IsSafeModeFirstName(name) || found.size() < kMostCollected) {
      // The files the folder is read for are kept whatever the limit: a folder holds one of each, so this costs six names at most. Without it a folder of tens
      // of thousands of names could leave settings.toml out of the list that exists to name it.
      found.push_back(name);
    } else {
      ++not_collected;
    }
  }
  // The files the folder is read for are never the ones left out; the others are cut at a limit, and the tail says how many.
  *names = config::ChooseSkippedNames(std::move(found), config::kSafeModeNameLimit, not_collected);
}

// The count is made once, before this, in this process and with or without consent. Nothing is sent for it.
bool LastRunIsOnRecord() {
  const base::HistogramBase* const found = base::StatisticsRecorder::FindHistogram(kLastRunRecordHistogram);
  return found && found->SnapshotSamples()->GetCount(kLastRunRecordRead) > 0;
}

// 60 seconds in: the start did not end early. The write is flushed to disk, so it is done on the thread pool; a quit before it runs still resets the count itself,
// and a task that is running when the process exits is waited for.
void OnResetTimer() {
  if (MarkerPath().empty()) return;
  base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                             base::BindOnce([](std::string path, int run) { Writer().ResetInBackground(path, run); }, MarkerPath(), MarkerRun()));
}

}  // namespace

#if !BUILDFLAG(IS_MAC)
bool PlatformOptionKeyHeld() { return false; }
#endif

bool SafeModeEnvironmentRequested(base::Environment* environment) {
  return VariableIsOne(environment, kSafeModeEnvironment) || VariableIsOne(environment, kSafeModeEnvironmentLowercase);
}

const SafeModeSession& SafeModeNow() { return Session(); }

ConfigFolderReveal CheckConfigFolderToReveal(const base::FilePath& folder) {
  ConfigFolderReveal reveal;
  if (folder.empty()) {
    reveal.notice = "No config folder could be chosen on this computer, so there is nothing to open.";
  } else if (!base::DirectoryExists(folder)) {
    reveal.notice = "The config folder is not there, so there is nothing to open. Crescent does not make it in safe mode.";
  } else {
    reveal.exists = true;
  }
  return reveal;
}

bool ConfigFolderIsLinked(const base::FilePath& folder, const base::FilePath& home) {
  for (base::FilePath path = folder; !path.empty(); path = path.DirName()) {
    if (base::IsLink(path)) return true;
    if (home.empty() || !home.IsParent(path.DirName())) break;
  }
  return false;
}

base::FilePath StartStateFile(const base::FilePath& user_data_dir) {
  if (user_data_dir.empty()) return base::FilePath();
  return user_data_dir.AppendASCII(config::kStartStateFileName);
}

void SetSafeModeResetDelayForTesting(base::TimeDelta delay) { ResetDelay() = delay; }

base::PlatformThreadId SafeModeTimerResetThreadForTesting() { return Writer().ResetThread(); }

int SafeModeMarkerRunForTesting() { return MarkerRun(); }

void SafeModeResetForTesting(const base::FilePath& marker, int run) { Writer().ResetInBackground(PathText(marker), run); }

void SetOptionKeyHeldForTesting(std::optional<bool> held) { OptionOverride() = held; }

void BeginSafeMode(const base::FilePath& user_data_dir, const base::FilePath& config_folder, bool folder_ok) {
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  const bool has_user_data_dir = command_line->HasSwitch("user-data-dir");
  int forced_count = 0;
  const bool forced = ForcedEarlyExits(&forced_count);
  // The count belongs to the folder the person's own browser uses. A copy started with --user-data-dir neither reads nor writes it, so its starts (a test copy
  // that is killed quickly) are never counted against that folder, and opening the folder later without the switch is not safe mode because of them. Only the
  // testing switch brings the count back, for a test.
  const bool marker_used = !user_data_dir.empty() && (!has_user_data_dir || forced);
  int early_exits = 0;
  std::optional<int> known_early_exits;
  MarkerPath().clear();
  if (marker_used) {
    base::CreateDirectory(user_data_dir);
    MarkerPath() = PathText(StartStateFile(user_data_dir));
  }
  if (forced) {
    early_exits = forced_count;
    known_early_exits = forced_count;
  } else if (marker_used) {
    const config::StartMarker marker = config::ReadStartMarker(MarkerPath());
    if (marker.ok) {
      early_exits = marker.early_exits;
      known_early_exits = marker.early_exits;
    } else {
      LOG(WARNING) << "Crescent safe mode: " << config::kStartStateFileName << " could not be read; the early-exit count starts again";
    }
  }
  const std::unique_ptr<base::Environment> environment = base::Environment::Create();
  const bool environment_requested = SafeModeEnvironmentRequested(environment.get());
  config::SafeModeInputs inputs;
  inputs.command_switch = command_line->HasSwitch(kSafeModeSwitch);
  inputs.environment = environment_requested;
  inputs.normal_restart = command_line->HasSwitch(kNormalRestartSwitch);
  // One shot: read here and taken off, so that a later restart of this process (an update, a relaunch) does not carry it on. Unless this process still sees
  // CRESCENT_SAFE_MODE=1: it cannot take the variable out of its own environment, and the process it starts inherits it where a relaunch hands the environment on
  // (not on macOS), so the switch stays with it and that process gives the same answer.
  if (inputs.normal_restart && !environment_requested) command_line->RemoveSwitch(kNormalRestartSwitch);
  // Option is not asked when the person just chose Restart Normally: they may still be holding it.
  inputs.option_key_held = !inputs.normal_restart && OptionKeyHeldNow();
  inputs.early_exits = early_exits;
  inputs.has_user_data_dir = has_user_data_dir;
  inputs.early_exits_forced = forced;
  const config::SafeModeDecision decision = config::DecideSafeMode(inputs);
  ResetTimer().Stop();
  MarkerRun() = Writer().Start(MarkerPath(), config::NextEarlyExits(early_exits));
  if (!MarkerPath().empty()) ResetTimer().Start(FROM_HERE, ResetDelay(), base::BindOnce(&OnResetTimer));

  SafeModeSession session;
  session.on = decision.on;
  session.reason = decision.reason;
  session.sentence = config::SafeModeReasonSentence(decision.reason);
  session.early_exits = known_early_exits;
  session.last_run_on_record = LastRunIsOnRecord();
  if (decision.on) {
    std::vector<std::string> names;
    config::SkippedCounts counts;
    config::SkippedFolder kind = config::SkippedFolder::kUnchosen;
    if (folder_ok) {
      session.revealed_folder = config_folder;
      const std::optional<std::string> home = environment->GetVar("HOME");
      if (ConfigFolderIsLinked(config_folder, home ? base::FilePath::FromUTF8Unsafe(*home) : base::FilePath())) {
        // A link is not followed: the names on the other side are another folder's. The person can still open it with Open Config Folder.
        kind = config::SkippedFolder::kLinked;
      } else if (base::DirectoryExists(config_folder)) {
        kind = config::SkippedFolder::kPresent;
        ListFolder(config_folder, &names, &counts);
      } else {
        kind = config::SkippedFolder::kMissing;
      }
    }
    session.skipped = config::SkippedSummary(names, counts);
    session.listing = config::SafeModeListingText(kind, names, counts);
  }
  Session() = std::move(session);
}

void RequestNormalRestart(PrefService* local_state, const char* restart_pref) {
  NormalRestart& restart = Restart();
  restart.watcher.Reset();
  restart.requested = true;
  restart.restart_pref = restart_pref ? restart_pref : "";
  if (!local_state || restart.restart_pref.empty()) return;
  restart.watcher.Init(local_state);
  restart.watcher.Add(restart.restart_pref, base::BindRepeating(&OnRestartPreferenceChanged));
}

void CancelNormalRestart() { Restart().requested = false; }

bool NormalRestartRequested() { return Restart().requested; }

void EndSafeModeRun() {
  ResetTimer().Stop();
  NormalRestart& restart = Restart();
  // Chromium has cleared its restart preference when it was cancelled; one that is not set now is not a restart, whatever was asked for before.
  const PrefService* prefs = restart.watcher.prefs();
  const bool restarting = restart.requested && (!prefs || restart.restart_pref.empty() || prefs->GetBoolean(restart.restart_pref));
  if (restarting) MakeCommandLineOrdinary();
  restart.requested = false;
  // The watcher goes before Local State does: a preference service does not outlive its observers.
  restart.watcher.Reset();
  Writer().End(MarkerPath());
  MarkerPath().clear();
}

}  // namespace crescent
