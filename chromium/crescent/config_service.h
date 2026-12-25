// Copyright 2026 Crescent Authors. MIT License.
// The browser's config folder (issue #279): plain-text files a person or their agent edits (settings.toml, keybindings.toml, links.toml, commands.jsonc), read as the shipped
// default plus the user's file, reloaded while the browser runs, and changed by the browser only one key at a time.
//
// ONE service for the whole browser: the folder belongs to the person, not to a Profile (it is "~/.config/crescent" or the Windows equivalent, see
// native/core/config/loader.h), so wiping a Profile or pointing --user-data-dir elsewhere never touches it.
//
// Threading. Everything that touches the disk (reads, the watcher, the debounce timer, writes, config-status.json) runs on one blocking-allowed sequence of
// the thread pool. Results come back to the UI thread (the sequence the service was made on): observers, Subscribe callbacks, the accessors below and the
// reply of WriteValue/RemoveValue all run there, and the accessors are UI-thread only.
//
// Shutdown. That sequence BLOCK_SHUTDOWN: a write that was asked for finishes (whole, old file or new, never half) even when the browser quits right after.
// The thread pool treats a delayed task of such a sequence as skip-on-shutdown, so the debounce, retry and look timers never hold a quit back. A reload that is
// running at that moment finishes too; it only reads.
//
// Seeing edits. The folder is watched. On macOS the watcher's events can be very late or lost, so the config files (not themes or hooks) are also looked at every
// second: a fingerprint of each, and a read only where one changed.
//
// The hooks folder (hooks/, crescent/hook_events.h) is watched with the rest: the service lists each event's hooks, with why one is skipped and how its last
// run went, in config-status.json and for Settings. It never runs one itself.
//
// Files that are not regular files (a pipe, a socket, a device) are never opened for reading or writing: opening a pipe can wait for ever. They show as
// "unreadable" (the shipped defaults: a broken build) and a write to one is refused. A file that cannot be told from "deleted" (a permission error, a config
// folder that is a symbolic link to an unmounted volume) is "unreadable" too, and keeps the last good values; only a file that is plainly absent from a folder
// that is there, or a folder that is not made yet, is "missing".
//
// The themes folder is watched with the rest (a linked themes folder, theme folder or theme file through its target), and Omarchy's current theme where Omarchy
// is installed: a change is read after the same quiet moment and installed (SetUserThemes, crescent/themes.h), so the windows repaint without a restart. A theme
// that stops loading keeps its last good version (crescent/theme_files.h, LoadThemes).
//
// The user's folder is never written by anything except WriteValue/RemoveValue, ChangeKeybindings, CopyExample, ResetFile and SaveTheme (each asked for by the
// person), WriteEntries (what arrives from the vault while "Sync my customizations" is on) and the ReadEntries that settles one that was cut short, MoveShortcuts (the one-time move of the shortcuts Settings saved before), CarryOutUndo (which the person agreed to), the removal of temporary files its own writes left, the
// migrations of a new version (native/core/config/migrations.h, by their rules) and OpenFolder's creation of the empty folder: not by the loader, not by the
// installation of an update (which replaces only the shipped defaults folder, read-only here).
#ifndef CRESCENT_CONFIG_SERVICE_H_
#define CRESCENT_CONFIG_SERVICE_H_

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/sequence_checker.h"
#include "base/synchronization/atomic_flag.h"
#include "base/task/sequenced_task_runner.h"
#include "base/threading/sequence_bound.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/theme_files.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/hooks.h>
#include <native/core/config/keybindings_edit.h>
#include <native/core/config/keybindings_map.h>
#include <native/core/config/keybindings_page.h>
#include <native/core/config/layout_map.h>
#include <native/core/config/links_map.h>
#include <native/core/config/loader.h>
#include <native/core/config/downloads_map.h>
#include <native/core/config/live_folders_map.h>
#include <native/core/config/menus_map.h>
#include <native/core/config/modes_map.h>
#include <native/core/config/program_rules.h>
#include <native/core/config/rules_map.h>
#include <native/core/config/theme_files.h>
#include <native/core/config/theme_save.h>
#include <native/core/config/toml.h>

class PrefService;

namespace crescent {

namespace fs {
struct Identity;
}
namespace sync {
struct EntryCheckpoint;
struct EntryNoteChange;
struct EntryNotes;
struct EntryStep;
}  // namespace sync
struct ConfigEntriesKnown;    // crescent/config_entries.h
struct ConfigEntriesRead;     // crescent/config_entries.h
struct ConfigEntriesWritten;  // crescent/config_entries.h
struct ConfigEntryNotes;      // crescent/config_entries.h
#if !BUILDFLAG(IS_WIN)
struct ConfigHistoryState;  // crescent/config_history.h
struct ConfigUndo;
struct ConfigUndoResult;
#endif

// The command-line switch and the environment variable that move the folder (test copies use them): an absolute path. An empty value, the root of the file
// system and the home folder itself are refused like a relative one (there is then no folder; nothing is read or written).
inline constexpr char kConfigDirSwitch[] = "crescent-config-dir";
inline constexpr char kConfigDirEnvironment[] = "CRESCENT_CONFIG_DIR";
// The command-line switch that replaces Omarchy's state folder (tests use it): an absolute path, refused like the config folder's.
inline constexpr char kOmarchyStateDirSwitch[] = "omarchy-state-dir";
// The status document in the user data directory.
inline constexpr char kConfigStatusFileName[] = "config-status.json";
// The record of the one-time move of the shortcuts Settings saved before, in the user data directory (config::ShortcutsMoveRecord).
inline constexpr char kShortcutsMoveFileName[] = "Shortcuts Move.json";
// The folder in the user data directory with one "<migration>.done" marker for each migration that is not to run again, and the folder of the shipped
// migrations inside the defaults folder.
inline constexpr char kConfigMigrationMarkersName[] = "config-migrations";
inline constexpr char kShippedMigrationsName[] = "migrations";

class ConfigObserver : public base::CheckedObserver {
 public:
  // `file` was (re)loaded and is different from before: its merged value (shipped default overlaid by the user's file) and its state. Called once per file with
  // its first state when the service starts, then only when the merged value or the state changed. UI thread.
  virtual void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) = 0;

 public:
  // The mode that is on, or what its file says, is different from before (ConfigService::active_mode()). UI thread.
  virtual void OnModeChanged() {}

 protected:
  ~ConfigObserver() override = default;
};

struct ConfigWriteResult {
  config::WriteStatus status = config::WriteStatus::kIoError;
  std::string message;  // a plain reason for a refusal or a failure, empty on success
  bool replaced = false;  // the file took the new text, even when reading it back then failed
  bool ok() const { return status == config::WriteStatus::kOk || status == config::WriteStatus::kUnchanged; }
};
using ConfigWriteCallback = base::OnceCallback<void(ConfigWriteResult)>;
// Who a write is for, as the history of the config folder lists it (crescent/config_history.h): the person in Settings, or a step that a new version makes by itself.
enum class ConfigWriter { kSettings, kUpdate };

// ---- SuperBoost's boost.toml (v0.2 step 6, PR 6) ----
// Why superboosts/<id>/boost.toml of `config_folder` cannot be written, as the switch and Settings show it: the config folder, superboosts/ or the boost's folder is a link,
// the file is a link (or has a second name), is not a regular file, is read-only or belongs to another user, or the folder cannot be written. kOk: it can be. `home` is the
// person's home folder (ConfigServiceOptions::home_folder). Blocking.
struct BoostWriteBlock {
  config::WriteStatus status = config::WriteStatus::kOk;
  std::string message;  // empty when it can be written
};
BoostWriteBlock CheckBoostWrite(const base::FilePath& config_folder, const base::FilePath& home, const std::string& id);
// ---- SuperBoost's zap.css (v0.2 step 7 of the plan's row list: Zap) ----
// One change to superboosts/<id>/zap.css: a rule added for `selector`, or the rule with it taken out (native/core/config/zap_css.h).
struct BoostZapChange {
  BoostZapChange();
  BoostZapChange(const BoostZapChange&);
  BoostZapChange& operator=(const BoostZapChange&);
  ~BoostZapChange();

  std::string id;
  std::string selector;
  bool remove = false;
  std::optional<size_t> index;  // of the rule to take out (config::ListZaps); none: the last that has `selector`
  std::string date;             // of the rule's line, "YYYY-MM-DD"
  bool create = false;          // the boost's folder is not there and is made. Refused when it is there
  bool http_toml = false;       // with `create`: and the boost.toml that takes http pages is written into it
  // What the write may go over (config::BoostFileSeen): when either file is not that, nothing is written.
  std::string toml_seen;
  std::string zap_seen;
};
struct BoostZapResult {
  BoostZapResult();
  BoostZapResult(const BoostZapResult&);
  BoostZapResult& operator=(const BoostZapResult&);
  ~BoostZapResult();

  ConfigWriteResult write;
  // What the two files are after the write (config::BoostFileSeen): the next change goes over these.
  std::string toml_seen;
  std::string zap_seen;
};
using BoostZapCallback = base::OnceCallback<void(BoostZapResult)>;

// Whether `host` is a public suffix, private registries included (config::BoostSuffixCheck, from Chromium's own list).
bool IsBoostPublicSuffix(std::string_view host);

using ConfigKeybindingsCallback = base::OnceCallback<void(config::KeybindingsSaved)>;  // ChangeKeybindings' and MoveShortcuts' reply
// One text of keybindings.toml in a few characters; "none" for no file.
std::string KeybindingsHash(const std::optional<std::string>& text);

// What CopyExample or ResetFile did.
struct ConfigExampleResult {
  enum class Status {
    kDone,            // the example is in place
    kAlreadyExample,  // Reset: the file is the shipped example already; nothing was written and no backup is kept
    kExists,          // CopyExample: the file is there; nothing was copied
    kLinked,          // Reset: a link, a hard link or a linked folder; Crescent does not change it
    kRefused,         // no such file, read-only, not a regular file, too large, or changed while it was being replaced
    kFailed,          // reading or writing failed
  };
  Status status = Status::kFailed;
  std::string message;  // a plain sentence for Settings
  std::string backup;   // Reset: the backup's name in the config folder
  config::LineDiff diff;  // Reset: from the old file to the example
};
using ConfigExampleCallback = base::OnceCallback<void(ConfigExampleResult)>;

// What SaveTheme did.
struct ConfigThemeResult {
  bool ok = false;
  std::string message;  // why not, as a sentence for the person
  std::string id;       // the new theme's folder name
};
using ConfigThemeCallback = base::OnceCallback<void(ConfigThemeResult)>;
using ConfigReadThemeCallback = base::OnceCallback<void(OneTheme)>;

struct ConfigServiceOptions {
  // The user's config folder; empty when none could be chosen, and empty in safe mode (then `folder_error` says why, and only the shipped defaults apply).
  base::FilePath config_folder;
  std::string folder_error;
  // Safe mode: the folder that was not read, so it can still be revealed. Empty otherwise.
  base::FilePath revealed_folder;
  // Set for a safe-mode start, and written into config-status.json. Empty otherwise.
  std::optional<config::SafeModeStatus> safe_mode;
  // The read-only shipped defaults folder (may be empty or missing: there are then no defaults).
  base::FilePath defaults_folder;
  // Where config-status.json is written; empty: not written.
  base::FilePath status_file;
  // Where MoveShortcuts keeps its record; empty: it moves nothing.
  base::FilePath shortcuts_move_file;
  // The person's home folder: a symbolic link between it and the config folder (a dotfile manager's ~/.config) makes that a linked folder, as the config folder
  // being a link does.
  base::FilePath home_folder;
  // Where the migration markers are kept (the user data directory's kConfigMigrationMarkersName); empty: no migration runs.
  base::FilePath migration_markers;
  // The data folder that the history of the config folder is kept in (crescent/config_history.h); empty: none is. Not used without `may_save_themes`, nor on Windows, nor where that
  // folder is in the config folder: the service makes it empty then.
  base::FilePath history_data_folder;
  // In a run with a data folder of its own, the config folder of the person's own browser, which no history is kept of here. Asked again while the browser runs. Else empty.
  base::FilePath persons_folder;
  // This run has a data folder of its own, and yet the config folder that the person's own browser uses. It keeps no history and neither saves nor adds shared files.
  bool persons_folder_elsewhere = false;
  // The files that this start's migrations changed (RunMigrations), by name, each with its text from before the first of them and from after the last. The history lists the two apart.
  std::map<std::string, std::pair<std::string, std::string>> migrated_texts;
  std::string migrated_folder;  // which folder that was, by volume and number (fs::FolderIdentity)
  // What this start's migrations did (RunMigrations), for config-status.json and Settings.
  std::vector<config::MigrationResult> migrations;
  // The themes as this start read them, shipped and the person's own (crescent/theme_files.h), for config-status.json and Settings.
  std::vector<config::ThemeStatus> themes;
  // The themes that come with Crescent, read once, at the start: the service and every look at one theme (ReadThemeNow) go by these. None, as in tests that make a
  // service of their own: the service reads them from `defaults_folder` when it is made.
  scoped_refptr<const base::RefCountedData<ShippedThemes>> shipped_themes;
  // The person's themes as this start installed them: what a theme that stops loading falls back to.
  std::vector<UserTheme> user_themes;
  // Omarchy's state folder, which "Follow Omarchy" reads; empty: not followed. Nothing is ever written there.
  base::FilePath omarchy_folder;
  // Whether SaveTheme, ChangeKeybindings and MoveShortcuts may write: not for a run with a data directory of its own (--user-data-dir) and the person's default config folder.
  bool may_save_themes = true;
  // Edits wait this long for a quiet moment before files are read again.
  base::TimeDelta debounce = base::Milliseconds(300);
  // The first wait before a theme's link that points nowhere is looked at again (LinkRetryWaits, crescent/theme_files.h).
  base::TimeDelta first_link_wait = kFirstLinkWait;
  // Tests only. Runs on the file sequence inside WriteValue, RemoveValue and ChangeKeybindings: with 1 after the backup is written (an existing file only has one)
  // and before the new text is, with 2 when the new text is on disk and before the last look at the file, and with 5 after that look, before the new file takes
  // the name. A test uses it to be the editor that saves in that window. ResetFile and a
  // migration run it with 3 in the same window: after their backup, before the file is looked at again. SaveTheme runs it with 4 after it has read the themes
  // and before it reads everything again.
  base::RepeatingCallback<void(int phase)> before_replace_for_testing;
  // Tests only: runs on the file sequence inside MoveShortcuts once it has read the file, before the write reads it again.
  base::RepeatingClosure before_move_write_for_testing;
  // Entry sync's notes (crescent/config_entries.h), and what Local State keeps of them, `id` and `count` of sync::EntryCheckpoint (no id: nothing). They say which nodes of menus.toml came from
  // another computer. Empty: none did. Not on Windows, where nothing arrives.
  base::FilePath entry_notes_file;
  std::string entry_notes_id;
  int64_t entry_notes_count = 0;
  // The mode that was on when the browser last ran (crescent/mode_pref.h); empty: none, and empty in safe mode.
  std::string active_mode;
  // Keeps which mode is on, for the next start. Run on the UI thread at each change. None: it is not kept.
  base::RepeatingCallback<void(const std::string& id)> save_active_mode;
  // Tests only: the config folder is on a volume that cannot create a file without replacing.
  bool cannot_create_for_testing = false;
};

// What ConfigServiceOptions::save_active_mode does in the browser: keeps the mode in Local State and asks for it to be written at once. No effect where the
// preference is not registered.
void SaveActiveModePref(PrefService* local_state, const std::string& id);

class ConfigService {
 public:
  explicit ConfigService(ConfigServiceOptions options);
  ConfigService(const ConfigService&) = delete;
  ConfigService& operator=(const ConfigService&) = delete;
  ~ConfigService();

  // ---- The browser's one service ----
  // Chooses the folder (switch > environment > default, native/core/config/loader.h), finds the shipped defaults folder, and starts the service. Called once from
  // the browser's startup, on the UI thread, with the user data directory (where config-status.json goes). A second call does nothing. A safe-mode start
  // (crescent/safe_mode.h) leaves the folder unread.
  static void StartBrowserService(const base::FilePath& user_data_dir);
  // Stops it at shutdown: the watcher and timer are cancelled on their sequence, and a write that was already asked for finishes first (it is atomic either way).
  // A clean quit also sets the early-exit count back to 0. Programs that are still running are told to stop here (the hooks' Detach, with the runner's Quit), and as the
  // last step the ones that ignored it are killed (ScriptRunner::KillLeftovers).
  static void StopBrowserService();
  // The browser's service; null before StartBrowserService and after StopBrowserService.
  static ConfigService* Get();
  // The folder the browser would use for these inputs, from the process's command line and environment (shared by Start and the tests of it).
  static config::FolderResult ResolveFolderFromProcess();
  static base::FilePath DefaultsFolderForApp();
  // Omarchy's state folder from the command line and environment (config::ResolveOmarchyFolder); empty when there is none to look at.
  static base::FilePath OmarchyFolderFromProcess();
  // Tests only: how often any service has made the notes of keybindings.toml (SubscribeToKeybindingsText).
  static int KeybindingsTextLooksForTesting();
  // Tests only: how often any service has read the folders again (a watcher's event, a timer, ReloadAll or a write).
  static int ReloadsForTesting();
  // Tests only: while held, the watchers of the folder, the themes, the hooks and links' targets are not heard from, as when macOS holds a new watcher's events
  // back; what they would report is dropped.
  static void HoldBackWatchersForTesting(bool held);
  // Tests only: no watcher of any service is still unheard from (macOS), so nothing is read in a watcher's place; and how many of ReloadsForTesting were.
  static bool AllWatchersHeardForTesting();
  static int UnheardReloadsForTesting();
  // Tests only: how many of ReloadsForTesting the watcher of the config folder did not ask for: a timer, a look, another watcher, a write or a caller did.
  static int UnwatchedReloadsForTesting();
  // Tests only: while held, the looks macOS makes at the config files beside the watchers do nothing, so that a test of a watcher is one of that watcher.
  static void HoldBackLooksForTesting(bool held);
  // Tests only: while held, a linked local/ folder is not looked at (every few seconds, on every system), so that a test of its watcher is one of that watcher.
  static void HoldBackLocalLookForTesting(bool held);
  // Tests only: how often the folder a linked local/ leads to has been watched anew, and how often such a watcher has called, in this process.
  static int LocalWatchesForTesting();
  static int LocalWatchEventsForTesting();
  // Tests only: how often such a watch was asked for, and a switch that makes asking fail. On Windows a linked local/ is never watched.
  static int LocalWatchTriesForTesting();
  static void FailLocalWatchForTesting(bool fail);
  // Tests only: how often a retry of such a watch was armed, how often the look at a linked local/ asked for a read, and how many looks there have been.
  static int LocalWatchRetriesForTesting();
  static int LocalLookReloadsForTesting();
  static int LocalLooksForTesting();
  // Tests only: while set, the files read through local/ cannot be read (as when an editor holds them), by the look at a linked local/ and by a load.
  static void FailLocalReadsForTesting(bool fail);
  // Tests only: while set, the look at a linked local/ finds its files' lookups failing with an I/O error, which says nothing of the files.
  static void FailLocalLookupsForTesting(bool fail);
  // Tests only: a file's change time is not part of its fingerprint (as on a file system whose time stamps are coarse, where an edit moves neither the write time
  // nor the size nor anything else a fingerprint holds; Windows keeps no change time). A saved-in-place file then looks as it did, as it can anywhere.
  static void HideChangeTimesForTesting(bool hidden);
  // Tests only: `hook` runs once on the file sequence, in the next reload, after it has read the files and before anything else follows (a folder that a linked
  // local/ leads to can then be moved away at just that moment).
  static void AfterNextReadsForTesting(base::OnceClosure hook);
  // What the watchers of linked themes have reported, errors not counted.
  static int ThemeWatchEventsForTesting();
  // Tests only: DefaultsFolderForApp gives this folder (empty: the app's own again).
  static void SetDefaultsFolderForTesting(const base::FilePath& folder);

  // The shipped migrations that have not run for this data directory, applied to the person's files at once, on the calling thread (which may block): startup
  // calls it before anything is read. Does nothing without `migration_markers`, a config folder or a shipped migrations folder. Returns what each one did.
  // Nothing is recorded in the history here: `migrated_texts` and `migrated_folder` (both or none) are what these options are to be, and the service records it on its file sequence.
  static std::vector<config::MigrationResult> RunMigrations(const ConfigServiceOptions& options, std::map<std::string, std::pair<std::string, std::string>>* migrated_texts = nullptr,
                                                            std::string* migrated_folder = nullptr);

  // Startup only, on the thread that creates the first Profile: modes/<id>.toml of `options`' folder, read once as every later load reads it; none when there
  // is no such mode to read.
  static std::optional<config::Mode> ReadModeOnce(const ConfigServiceOptions& options, const std::string& id);

  // Reads everything and starts watching. Idempotent.
  void Start();
  // Reads every file again (the shipped defaults too), without waiting for the watcher.
  void ReloadAll();
  // ReloadAll, then `done` on the UI thread once what was read has been taken in: statuses() and status_line() are then of this reading.
  void ReloadAllThen(base::OnceClosure done);
  // Crescent's own version, as post-update is told it; empty where a build has none. May read a file (Linux).
  static std::string AppVersion();

  void AddObserver(ConfigObserver* observer);
  void RemoveObserver(ConfigObserver* observer);
  // For an observer that may outlive the service: the service tells nobody that it is going (its observers may be gone first).
  base::WeakPtr<ConfigService> AsWeakPtr() { return weak_factory_.GetWeakPtr(); }
  // `callback` runs after any file's state, the folder, or the folder's existence changed. For a view that shows the status line.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);
  // `callback` runs after the text of keybindings.toml or its notes (keybindings_text below) are other than before; nobody else is told of a change that is only that.
  // They are made while somebody is subscribed: the first subscriber gets them from what was last read, without another read, or from the first load when that is still
  // to come. One who comes later finds them there, or on their way.
  base::CallbackListSubscription SubscribeToKeybindingsText(base::RepeatingClosure callback);
  // `callback` runs after something under mods/ (a file edited, a folder added, removed or renamed) is not what it was at the last look, a moment after the change settles.
  // It says only that: the mods service reads the folder itself (it is not told at startup, where it reads the folder first).
  base::CallbackListSubscription SubscribeToMods(base::RepeatingClosure callback);
  // `callback` runs after something under superboosts/ is not what it was at the last look, a moment after the change settles (v0.2 step 6). It says only that: the
  // SuperBoost engine reads the folders itself (it is not told at startup, where it reads them first).
  base::CallbackListSubscription SubscribeToSuperBoosts(base::RepeatingClosure callback);
  // `callback` runs after something under pages/ is not what it was at the last look, a moment after the change settles (v0.2 step 7). It says only that: the page
  // service (crescent/pages_service.h) reads the folders itself. The first look is not a change.
  base::CallbackListSubscription SubscribeToPages(base::RepeatingClosure callback);
  // `callback` runs after a template of themed/ or local/themed.toml is not what it was at the last look (themed_stamp.h), a moment after the change settles. It says only that:
  // the themed service (crescent/themed_service.h) reads the files itself. The first look is not a change.
  base::CallbackListSubscription SubscribeToThemed(base::RepeatingClosure callback);
  // What the last pass of the theme templates did (crescent/themed_service.h), for config-status.json (`themed`) and Settings; none before the first. Subscribe callbacks run
  // after it is set.
  void SetThemedStatus(config::ThemedStatus status);
  // What is wrong with pages.toml and what it names (crescent/start_pages.h), for config-status.json (`pagesSchedule`). One for each Profile, by its folder; none takes a
  // Profile's away.
  void SetPagesScheduleStatus(const std::string& profile, std::optional<config::PagesScheduleStatus> status);
  const std::optional<config::ThemedStatus>& themed_status() const { return themed_; }

  // What the UI thread has been told so far (empty before the first load finishes).
  const base::FilePath& config_folder() const { return options_.config_folder; }
  // The home folder above which a link does not count (ConfigServiceOptions::home_folder).
  const base::FilePath& home_folder() const { return options_.home_folder; }
  const base::FilePath& defaults_folder() const { return options_.defaults_folder; }
  // Whether this run may write themes into the config folder (ConfigServiceOptions::may_save_themes).
  bool may_save_themes() const { return options_.may_save_themes; }
  // The same rule, for keybindings.toml.
  bool may_change_files() const { return options_.may_save_themes; }
  // ConfigServiceOptions::persons_folder_elsewhere: told by which folder it is, whatever name or link it was given.
  bool persons_folder_elsewhere() const { return options_.persons_folder_elsewhere; }
  const base::FilePath& persons_folder() const { return options_.persons_folder; }
  // The sequence everything that reads or writes the config folder runs on: theme sync's files too (crescent/theme_sync_host.h).
  scoped_refptr<base::SequencedTaskRunner> file_runner() const { return file_runner_; }
  // What config-status.json says of theme sync; none while it is off.
  void SetThemeSyncReport(std::optional<config::ThemeSyncReport> report);
  // The same of "Sync my customizations"; none while it is off.
  void SetEntrySyncReport(std::optional<config::EntrySyncReport> report);
  // What config-status.json says of the account link (configSync.link; never an account or an email); none while no link is stored and no sync switch is on.
  void SetConfigSyncReport(std::optional<config::ConfigSyncReport> report);
  const std::string& folder_error() const { return options_.folder_error; }
  // True for a start that did not read the config folder on purpose (crescent/safe_mode.h).
  bool safe_mode_on() const { return options_.safe_mode.has_value() && options_.safe_mode->on; }
  const std::optional<config::SafeModeStatus>& safe_mode() const { return options_.safe_mode; }
  // The folder safe mode did not read. Empty when this is not a safe-mode start, or no folder could be chosen.
  const base::FilePath& revealed_folder() const { return options_.revealed_folder; }
  bool folder_exists() const { return folder_exists_; }
  bool loaded() const { return loaded_; }
  const std::vector<config::FileStatus>& statuses() const { return statuses_; }
  const config::FileStatus* status(const std::string& file) const;
  // The merged value of a file (the shipped default alone when there is no user file); null for an unknown file or before the first load.
  const config::Value* merged(const std::string& file) const;
  config::StatusLine status_line() const { return config::SummarizeStatus(statuses_, options_.themes); }
  const std::vector<config::ThemeStatus>& themes() const { return options_.themes; }

  // Creates the (empty) config folder if it is missing, on the file sequence, and replies on the UI thread whether it now exists. The one thing besides the writes
  // below that makes something in the user's area; nothing is put inside it. Settings calls it right before it reveals the folder.
  void EnsureFolderExists(base::OnceCallback<void(bool)> callback);

  // ---- Changing one key (Settings calls these through FileSettings::Write, crescent/file_settings.h) ----
  // Both run on the file sequence and reply on the UI thread. They create the folder and the file when missing (a new file starts with a short comment header),
  // keep the file as it was as "<file>.bak" (one backup, overwritten each time), change only that key's bytes, write whole files only, read the file back and
  // check it.
  // Refused, with the reason in the result: a symbolic link (a dotfile manager's), a read-only file, a file over 1 MiB, a file that does not parse, a file that is
  // not a regular file, an unknown file, and a file whose mode, owner, group, access list or extended attributes the new file could not be given.
  // The steps: the backup is written as a copy of the bytes the change was made from; the new text goes into a file beside the target with the old file's
  // metadata, and is flushed to disk; the target is looked at again and compared with what it looked like when it was read (link or not, size, modification and
  // change time, inode, and its bytes), and where it differs the write stops with WriteStatus::kFileChanged ("try again"); then one rename gives the new file
  // the name. Nothing else ever renames over or away from the target, and nothing is taken back. A missing file is created by one rename that replaces nothing;
  // on a volume that cannot do that, it is not created. A save that lands between the last look and the rename is overwritten (as between any two editors). A
  // temporary file that a crash left (for one of the config files or their backups, in a plain folder of this user's) is removed at the next start or write.
  void WriteValue(const std::string& file, config::Path path, config::Value value, ConfigWriteCallback callback, ConfigWriter writer = ConfigWriter::kSettings);
  void RemoveValue(const std::string& file, config::Path path, ConfigWriteCallback callback);
  // Writes one key of superboosts/<id>/boost.toml (the SuperBoost's switch; native/core/config/boost_write.h), making the file with a header when there is none. Refused,
  // with the reason: a run that may not change the person's files (may_change_files()), an id that is not a boost's folder name or has no folder, what CheckBoostWrite
  // refuses, what WriteValue refuses of a file (too large, not parsing, changed since it was read), and a result that no longer reads as a clean boost.toml. As WriteValue
  // otherwise: "boost.toml.bak" is kept, the whole file is written, and it is read back. `seen` is what the switch was shown from (config::BoostFileSeen): the file must still be that.
  // A second write for a boost whose write is under way is refused. When a write has been answered, whatever the answer, every subscriber of SubscribeToSuperBoosts is
  // told, so that the engine of every Profile reads the folders again.
  void WriteBoostValue(const std::string& id, config::Path path, config::Value value, const std::string& seen, ConfigWriteCallback callback);
  // Adds or takes out one Zap of superboosts/<id>/zap.css, as WriteBoostValue writes boost.toml: the same refusals, "zap.css.bak", only over the files that were seen,
  // one write at a time for a boost, and every subscriber of SubscribeToSuperBoosts told. With `create` the folder (and superboosts/ and the config folder) is made
  // first, and taken away again, with what was put in it, when the Zap cannot be written.
  void WriteBoostZap(BoostZapChange change, BoostZapCallback callback);

#if !BUILDFLAG(IS_WIN)
  // ---- Entry sync (crescent/config_entries.h; docs/plans/v0.2/entry-sync.md). Only crescent/entry_sync_host.h calls these. ----
  // They run on the file sequence and reply on the UI thread. `notes_file` holds the notes: each call reads them there, so one that is asked for before the answer to another arrived has
  // what that one left. ReadEntries and WriteEntries are refused, with the reason in `problem`: a run that may not change the person's files (may_change_files()), one with
  // the config folder of another run (persons_folder_elsewhere()), a safe-mode start, a file whose entries do not sync, and what ResetFile calls a link: a linked file, a hard link, a linked config folder, a file or folder of another user.
  // Checks the notes against what the caller knows, settles a write of `file` that was cut short, and reads the file. After each answer the caller keeps `id` and `count` of its notes as the
  // checkpoint for the next call; notes without an id say nothing of it. `file` is sync::kEntryModesFile for all modes at once, here and in WriteEntries. Refused as well once `cancel` is set (it may be null, here and below): nothing is changed then.
  void ReadEntries(const std::string& file, const base::FilePath& notes_file, ConfigEntriesKnown known, scoped_refptr<base::RefCountedData<std::atomic<bool>>> cancel,
                   base::OnceCallback<void(ConfigEntriesRead)> callback);
  // Takes over the notes of the plan that was made from `read`, and writes what it takes (sync::WriteEntryFile): a copy in config-backups/ first, then the exchange that keeps a save made in the meantime. "<file>.bak" is not
  // touched. The file is read again at once, as after a write of Settings'. The caller drops a take whose row has another journal number by now than the step (sync::EntryStep::record_seq),
  // and plans the file again. What was written is in the history as sync's own change. Nothing is written once `cancel` is set: that is
  // looked at when the task runs and once more right before the exchange.
  void WriteEntries(const std::string& file, const base::FilePath& notes_file, ConfigEntriesRead read, std::vector<sync::EntryStep> steps, scoped_refptr<base::RefCountedData<std::atomic<bool>>> cancel,
                    base::OnceCallback<void(ConfigEntriesWritten)> callback);
  // Right before each command, and the command is made only with what it answers: looks at `file` once more, and notes the send when the setting still has the value, or still is absent, as in
  // the step, in the folder and with the marker of the read (`read_from`: ConfigEntriesRead::file.folder; for a mode, whose `file` is its own one, `modes_from`: file.modes). Else `changed`, and
  // nothing is noted. Refused where WriteEntries is.
  void NoteEntrySend(const std::string& file, const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, const std::optional<fs::Identity>& read_from,
                     const std::optional<fs::Identity>& modes_from, sync::EntryNoteChange change, scoped_refptr<base::RefCountedData<std::atomic<bool>>> cancel, base::OnceCallback<void(ConfigEntryNotes)> callback);
  // Reads the notes, runs `change` on them on the file sequence, and saves them. Not when they are missing or older than the checkpoint.
  void ChangeEntryNotes(const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, base::OnceCallback<void(sync::EntryNotes*)> change,
                        base::OnceCallback<void(ConfigEntryNotes)> callback);
#endif

#if !BUILDFLAG(IS_WIN)
  // ---- The history of the config folder, and undo (crescent/config_history.h; Settings > Advanced > Changes) ----
  // Whether this run records what changes in the config folder: not in safe mode, nor where it may not change the person's files. Decided once, when the service is made.
  bool keeps_history() const { return !options_.history_data_folder.empty(); }
  // The folder that ReadConfigHistoryRows and ReadConfigHistoryChange read.
  const base::FilePath& history_data_folder() const { return options_.history_data_folder; }
  // How the recording goes. Null before its first answer.
  const ConfigHistoryState* history_state() const { return history_state_.get(); }
  // `callback` runs when that is another one, or the list is.
  base::CallbackListSubscription SubscribeToHistory(base::RepeatingClosure callback);
  // The name of a damaged history that was put aside, for the one who asks first; then empty.
  std::string TakeDamagedHistoryName();
  // Records what is there now and says what an undo of change `n` would do. Nothing is changed. The reply runs on the UI thread, and may come after the service is gone.
  void PlanUndo(uint64_t n, bool back_to_before, base::OnceCallback<void(std::unique_ptr<ConfigUndo>)> callback);
  // Carries out that very plan, which the person has seen and agreed to, and reads the files again. The reply as above; the undo itself is finished also when the service goes.
  void CarryOutUndo(std::unique_ptr<ConfigUndo> undo, base::OnceCallback<void(ConfigUndoResult)> callback);
  // Removes every kept version and starts again. The reply is empty, or says why some of it is still there. The subscribers hear of it before anything is removed: what they show of an
  // older history is to go, and an undo that was planned in it changes nothing any more.
  void ForgetHistory(base::OnceCallback<void(std::string)> callback);
  // How often that was asked for. What was read or planned at another count is of an older history.
  int history_forgets() const { return history_forgets_; }
  // Until the last one is answered. No page shows or offers anything of the history then; the subscribers hear of the end too, before the reply.
  bool history_forgetting() const { return history_forgetting_ > 0; }
#endif

  // ---- Settings > Shortcuts (native/core/config/keybindings_edit.h) ----
  // Reads keybindings.toml, makes the change on its text and writes it as WriteValue does (the same refusals, backup, check for an editor's save in the middle
  // and read-back), then reads the file again. A hard link, a linked config folder and a file or folder of another user are refused too, as by ResetFile. The
  // reply runs on the UI thread, and not at all once the service is gone.
  void ChangeKeybindings(config::KeybindingsChange change, ConfigKeybindingsCallback callback);
  // The one-time move of the shortcuts Settings saved before (`change` is Kind::kMoveSaved), by config::RunShortcutsMove with `shortcuts_move_file` as its
  // record. ok: done, now or before, and recorded. What was left out, or why it failed, is listed in config-status.json. The reply as above.
  void MoveShortcuts(config::KeybindingsChange change, ConfigKeybindingsCallback callback);
  // Tests only: the clean-up of temporary files, as a write beside this one would make it.
  static void RemoveLeftoversForTesting(const base::FilePath& folder);

  // ---- Copy example and Reset (config::kExampleFiles) ----
  // Both run on the file sequence and reply on the UI thread, and the file is read again at once, as after a write.
  // CopyExample puts the person's copy of the shipped example (config::UserExample) in a config folder that does not hold the file (0600; the folder is made, 0700, if needed). It never replaces anything.
  void CopyExample(const std::string& file, ConfigExampleCallback callback);
  // ResetFile keeps the file as "<file>.bak.<unix seconds>" (never over an older backup) and puts the shipped example in its place. A link, a hard link, a file
  // in a linked folder and a read-only file are never changed. The replacement is a new file with the old one's mode, owner, group, access list and extended
  // attributes (tags are among them); where one of those cannot be kept, nothing is changed.
  void ResetFile(const std::string& file, ConfigExampleCallback callback);
  // ---- Save as theme ----
  // Writes `theme` as a new folder under themes/ (config::BuildSavedThemeFile; 0700 and 0600), named from its name and numbered where that is taken; nothing
  // that is there is ever replaced. Refused where this run may not write the folder, where the config folder or its themes folder is a link, for a name a theme
  // already has (ignoring case and spaces around it), and where the themes folder already has as many themes as are read. On success the
  // person's themes are read again and installed (SetUserThemes) before the reply, and Subscribe callbacks run. Runs on the file sequence.
  void SaveTheme(config::SavedTheme theme, ConfigThemeCallback callback);

  // ---- A look at a theme that need not be in use ----
  // Reads one of the person's themes from the disk (ReadOneTheme), whether or not its last change was seen yet. The themes in use, their statuses, the watchers
  // and config-status.json stay as they are, and no subscriber runs. The reply runs on the UI thread, and may come after the service is gone. The read is on a thread
  // of its own, not on the file sequence, so one that is stuck (a theme on a volume that does not answer) holds up neither the config folder nor the shutdown; it is for
  // the caller to bound how many are under way. Once `stop` is set no further file is opened, and what comes back means nothing. No file of the app is read again: a
  // theme that is based on one that comes with Crescent is based on what the themes in use are (ConfigServiceOptions::shipped_themes).
  void ReadThemeNow(const std::string& id, scoped_refptr<base::RefCountedData<base::AtomicFlag>> stop, ConfigReadThemeCallback callback);

  // The config folder, or a folder between the home folder and it, is a symbolic link.
  bool folder_linked() const { return folder_linked_; }
  // A new file can be made in the config folder (or the folder made).
  bool folder_writable() const { return !folder_read_only_; }
  const std::vector<config::MigrationResult>& migrations() const { return options_.migrations; }

  // Every Profile's name as Profiles shows it (empty: not known). The file sequence checks links.toml's rules against it, once the file is read and again whenever
  // the list changes: a rule whose `profile` names no Profile becomes a warning in links.toml's entry of config-status.json, and only there (it does not change the
  // file's status or what observers are told). Safe to call before the first load; the first document then already holds the warnings.
  void SetProfileNames(std::vector<std::string> names);

  // keybindings.toml as the file sequence resolved it for this system (config::ResolveKeybindings, once for each change of the file or of commands.jsonc), from
  // the last text that parsed. Null before the first load. Where an edit only moved the lines (config::SameButForLines), their numbers in it stay the earlier ones.
  const config::KeybindingsResolved* keybindings_resolved() const { return keys_.has_value() ? &*keys_ : nullptr; }
  // The file itself as it was last read, ready to draw, for Settings > Shortcuts > Keybindings file (config::BuildKeybindingsPage): the start of its text, also when it does
  // not parse (empty while there is none, or it cannot be read), and the notes of those lines (config::DescribeKeybindingLines). Only while somebody has subscribed to it
  // (SubscribeToKeybindingsText). Made on the file sequence and bounded there (config::kMaxShownFileLines, kMaxShownLineBytes). Nothing here is logged.
  const config::ShownFile& keybindings_text() const { return keys_text_; }
  const std::vector<config::KeyLineNote>& keybindings_lines() const { return keys_lines_; }
  // When that text was read (null: nothing is known of it yet), and whether an earlier version's keys are in use because this one cannot be read.
  base::Time keybindings_read_time() const { return keys_read_time_; }
  bool keybindings_older_in_use() const { return keys_older_in_use_; }
  // The choices Settings > Shortcuts has saved. Where one keeps a line of keybindings.toml from doing anything, that is a warning in the file's entry of
  // config-status.json, and only there. Safe to call before the first load.
  void SetShortcutOverrides(std::vector<config::SettingsKey> overrides);

  // ---- Hooks ----
  // What the hooks folder holds, with each hook's last run; empty before the first load. UI thread.
  const config::HooksStatus& hooks_status() const { return hooks_; }
  // A hook ended (`path` under hooks/), or one was skipped (`path` empty): the folder is looked at again and the status written.
  void ReportHookRun(const std::string& path, const config::HookRun& run);

  // ---- Programs ----
  // The programs the files declare, for config-status.json (`programs`), each with why it does not run, if it does not. The service adds each one's last run, from
  // ReportProgramRun. Whoever reads a file declares its kind ("command": CommandFileEntries, for the `run` entries and `run` steps of commands.jsonc; "live_folder":
  // LiveFolderFileEntries, for live-folders.toml; "widget": ScriptWidgets, for layout.toml), each time it has read the entries: the programs of `kind` are replaced by those of `programs` that are of that kind,
  // and the others are left as they are. Safe to call before the first load.
  void SetDeclaredProgramsOfKind(std::string kind, std::vector<config::ProgramEntry> programs);
  // The Live Folders a program fills, for config-status.json (`liveFolders`): one item for each folder of each Profile that has one. Safe to call before the first load.
  void SetLiveFolderStatuses(std::vector<config::LiveFolderStatus> folders);
  // The mods of one Profile, for config-status.json (`mods`): what `profile` had before is replaced. Safe to call before the first load.
  void SetModStatuses(std::string profile, std::vector<config::ModStatusEntry> mods);
  // The mods of one Profile that are on with a side panel, and those on with a page, by mod id (mod_panel_ids.h): what `profile` had before is replaced. From the first call, keybindings.toml,
  // menus.toml and layout.toml take the id of a panel or a page of such a mod only, and they are read again at each change.
  void SetModPanels(std::string profile, std::vector<std::string> mods, std::vector<std::string> pages);
  // A program ended (or could not be started). The runner (crescent/script_runner.h) tells this. The run is shown on the entry that declares that very program (same
  // kind, id, declaring file and the real path of the program, every link followed, which is worked out for the entry when the status is written: config::LastRunIsOf), so a
  // `local/` entry that replaces a shared one with another program, or a `scripts/` link that was pointed at another folder, does not show the other program's run. A run
  // of a program that is not declared is remembered, and shown once it is.
  void ReportProgramRun(config::ProgramLastRun last);

  // links.toml as the file sequence resolved it (config::ResolveLinks, once for each change of the file), delivered with the file's value: the UI thread never
  // resolves it again. Null before the first load.
  const config::LinksResolved* links_resolved() const { return links_.has_value() ? &*links_ : nullptr; }

  // rules.toml with local/rules.toml laid over it (config::CombineRuleFiles), delivered with rules.toml's value. Null before the first load.
  const config::RulesResolved* rules_resolved() const { return rules_.has_value() ? &*rules_ : nullptr; }

  // What the Profiles lack of what rules.toml names (crescent/rules_file.h): listed with rules.toml in config-status.json. Replaces what was said before.
  void SetRulesNotes(std::vector<std::string> notes);

  // commands.jsonc with local/commands.jsonc laid over it, as the file sequence resolved them (config::CombineCommandFiles, once for each change of either file), delivered
  // with commands.jsonc's value: the UI thread never resolves it again. Each entry says which file holds it (config::CommandFileOf). local/commands.jsonc has its own status
  // while it is there, and its own last good values. Null before the first load. With no config folder (safe mode, or none chosen) it holds the shipped default alone.
  const config::CommandsResolved* commands_resolved() const { return commands_.has_value() ? &*commands_ : nullptr; }

  // menus.toml with local/menus.toml laid over it, as the file sequence resolved them (config::CombineMenuFiles, once for each change of either file or of
  // commands.jsonc, whose entries a row may name), delivered with menus.toml's value. local/menus.toml has its own status while it is there, and its
  // own last good values. Null before the first load. With no config folder (safe mode, or none chosen) it holds the shipped default alone, which has no menus.
  const config::MenusResolved* menus_resolved() const { return menus_.has_value() ? &*menus_ : nullptr; }
  // The ids of the nodes of it that came from another computer and are as they came, and that local/menus.toml does not write (sync::ArrivedMenuNodes), delivered with menus.toml's value, and
  // again when the notes of entry sync say something else. Whoever shows or runs one asks first whether it starts a program (crescent/menu_file_entries.h).
  const std::set<std::string>& arrived_menu_nodes() const { return arrived_menu_nodes_; }

  // live-folders.toml with local/live-folders.toml laid over it, as the file sequence resolved them (config::CombineLiveFolderFiles, once for each change of either file),
  // delivered with live-folders.toml's value. Each entry says which file declares it. local/live-folders.toml has its own status while it is there, and its own last good
  // values. Null before the first load. With no config folder (safe mode, or none chosen) it holds the shipped default alone, which declares none.
  const config::LiveFoldersResolved* live_folders_resolved() const { return live_folders_.has_value() ? &*live_folders_ : nullptr; }

  // downloads.toml with local/downloads.toml laid over it, as the file sequence resolved them (config::CombineDownloadFiles, once for each change of either file or of
  // local/paths.toml), delivered with downloads.toml's value. Each rule says which file declares it. local/downloads.toml has its own status while it is there, and its own
  // last good values. Null before the first load. With no config folder (safe mode, or none chosen) it holds the shipped default alone, which has no rules.
  const config::DownloadsResolved* downloads_resolved() const { return downloads_.has_value() ? &*downloads_ : nullptr; }

  // layout.toml and local/layout.toml as the file sequence resolved them together (config::CombineLayoutFiles), delivered with layout.toml's value: again for each change
  // of either file, of commands.jsonc (whose entries a click may name) or of local/paths.toml (whose places a program may name). Each widget says which of the two
  // files declared it. Null before the first load. With no config folder (safe mode, or none chosen) it holds the shipped default alone, which declares no widgets.
  // local/layout.toml has its own status (statuses(), status()) while it is there, and keeps its own last good values. ScriptWidgets (script_widgets.h)
  // runs the widgets' programs.
  // While a mode is on, this is the layout with the mode laid over it (config::OverlayModeLayout); everything that draws a widget reads it here.
  const config::LayoutResolved* layout_resolved() const { return effective_layout_.has_value() ? &*effective_layout_ : nullptr; }

  // ---- Modes (modes/<id>.toml; native/core/config/modes_map.h) ----
  // One mode is on at a time, for the whole browser. Its settings, rules and widgets are laid over the person's own where they are read; nothing of it is written
  // into the person's files or preferences, so turning it off gives back what was there. merged() is always the person's own files alone.
  // The modes whose files have been read, by id. A file that no longer reads keeps its last good version while the browser runs.
  const std::vector<config::Mode>& modes() const { return modes_; }
  const config::Mode* FindMode(std::string_view id) const;
  // The id of the mode that is selected; empty when none is.
  const std::string& active_mode_id() const { return active_mode_; }
  // The selected mode as it is applied; null when none is selected, or its file has not been read.
  const config::Mode* active_mode() const { return FindMode(active_mode_); }
  // Turns the mode `id` on in place of the one that is on; an empty `id` turns modes off. False, and nothing changes, for an id with no mode that has been read.
  // Applied before it returns: observers hear OnModeChanged, then Subscribe callbacks run.
  bool SetActiveMode(const std::string& id);
  // The same for a person or a script that names a mode, or config::kModeOff, and hears why nothing changed.
  enum class ModeSwitch { kSwitched, kSafeMode, kDoesNotRead, kMissing };
  ModeSwitch SwitchMode(const std::string& id);
  // `base` (rules.toml with local/rules.toml, resolved) with the active mode's rules laid over it. Whatever acts on the rules asks through this.
  config::RulesResolved RulesWithMode(const config::RulesResolved& base) const;

  // Tests only: the platform watcher on the target of this file's symbolic link reports an error, as the system can. The folder's watcher must go on, and the
  // target's is made again by the next reload.
  void SimulateTargetWatcherErrorForTesting(const std::string& file);
  // Tests only: the watcher of a linked local/ folder reports an error. It is made again, but not at once.
  void SimulateLocalWatcherErrorForTesting();
  // Tests only: one look at a linked local/ (as the timer makes every 2 seconds), now. `done` runs after it; a reload it asks for follows its own debounce.
  void LookAtLocalForTesting(base::OnceClosure done);

 private:
  class Worker;
  struct FileUpdate;
  struct UpdateBatch;
  struct ThemeSaved;
  struct ModesState;
  struct KeysText;

  void KeysTextSubscriberGone();
  void ApplyLayoutMode();
  void TellModeChanged();
  void ApplyThemes(LoadedThemes themes);
  void OnUpdates(UpdateBatch batch);
  void OnThemeSaved(ConfigThemeCallback callback, ThemeSaved saved);
#if !BUILDFLAG(IS_WIN)
  void OnHistory(ConfigHistoryState state);
  void OnHistoryForgotten(base::OnceCallback<void(std::string)> callback, std::string why);
#endif
  void OnKeybindingsChanged(ConfigKeybindingsCallback callback, config::KeybindingsSaved result);
  static void BoostZapWritten(base::WeakPtr<ConfigService> service, const std::string& id, BoostZapCallback callback, BoostZapResult result);
  static void BoostWritten(base::WeakPtr<ConfigService> service, const std::string& id, ConfigWriteCallback callback, ConfigWriteResult result);

  ConfigServiceOptions options_;
  scoped_refptr<base::SequencedTaskRunner> file_runner_;
  base::SequenceBound<Worker> worker_;
  bool started_ = false;
  bool loaded_ = false;
  bool folder_exists_ = false;
  bool folder_linked_ = false;
  bool folder_read_only_ = false;
  std::vector<config::FileStatus> statuses_;
  std::map<std::string, config::Value> merged_;
  std::optional<config::LinksResolved> links_;
  std::optional<config::CommandsResolved> commands_;
  std::optional<config::KeybindingsResolved> keys_;
  int keys_watch_ = 0;  // which answer of the worker is the one asked for last (Worker::WatchKeysText)
  config::ShownFile keys_text_;
  std::vector<config::KeyLineNote> keys_lines_;
  base::Time keys_read_time_;
  bool keys_older_in_use_ = false;
  std::optional<config::MenusResolved> menus_;
  std::set<std::string> arrived_menu_nodes_;
  std::optional<config::LiveFoldersResolved> live_folders_;
  std::optional<config::RulesResolved> rules_;             // the person's own
  std::optional<config::DownloadsResolved> downloads_;
  std::optional<config::LayoutResolved> layout_;          // the person's own
  std::optional<config::LayoutResolved> effective_layout_;  // with the active mode over it
  std::vector<config::Mode> modes_;
  int mode_switch_ = 0;  // counts SetActiveMode, so that what the file sequence found before a switch does not undo it
  std::string active_mode_;
  config::HooksStatus hooks_;
  std::optional<config::ThemedStatus> themed_;
  base::ObserverList<ConfigObserver> observers_;
  base::RepeatingClosureList subscribers_;
  base::RepeatingClosureList keys_text_subscribers_;
  base::RepeatingClosureList mods_subscribers_;
  base::RepeatingClosureList superboost_subscribers_;
  base::RepeatingClosureList pages_subscribers_;
  base::RepeatingClosureList themed_subscribers_;
  std::set<std::string> boost_writes_;  // the boosts whose switch is being written
#if !BUILDFLAG(IS_WIN)
  std::unique_ptr<ConfigHistoryState> history_state_;
  std::string history_damaged_taken_;  // the name TakeDamagedHistoryName has given
  int history_forgets_ = 0;
  int history_forgetting_ = 0;
  base::RepeatingClosureList history_subscribers_;
#endif
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ConfigService> weak_factory_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONFIG_SERVICE_H_
