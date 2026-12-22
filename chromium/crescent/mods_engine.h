// Copyright 2026 Crescent Authors. MIT License.
// What a Profile does with the mods in the config folder (v0.2 step 7, PR 13): reads mods/, stages each valid mod into the Profile, and keeps what runs equal to what the person
// turned on. The decisions are plain functions in native/core/config/mods_state.h (tested by ctest); this class carries them out against a ModsHost, which is Chromium's
// extension system in the browser (mods_service.cc) and a fake in the smoke (mods_service_smoke.cc).
//
// A mod is off until a person turns it on in Crescent's own window (row 14 calls TurnOn with the content hash it showed). Nothing in the config folder can turn one on. On
// and the content that was approved are kept in the Profile's preferences (`crescent.mods`, never in the config folder, never synced).
//
// Everything here runs on the UI sequence. Reading and staging (disk) run on `blocking_runner`, one task at a time in order, and what they find is carried out on return.
// POSIX only, like the file layer under it; the Windows build has the service's stub.
//
// What lets a mod run (the rules of this round, in one place):
//  * A live record. Chromium refuses every extension inside a staging folder unless the engine has a record for exactly that extension, that folder, that content and that
//    generation (staged_mod_policy.h). The record is made after the staged copy is read back and compared with what was approved, and it stays while the mod is meant to be on
//    and that generation is current: every question Chromium asks about exactly that extension is answered yes. It is taken back when the mod is turned off, changes, is removed
//    or is uninstalled.
//  * One operation at a time for a mod. A load, an enable and the read-back that follows a load are one attempt, and a mod has at most one under way. Each attempt has an id, and
//    each step of it names it, so a step of an attempt that is over is ignored. The generation of a mod is the revision of what the person wants (on, off, changed, removed); an
//    attempt that finishes for an older generation is discarded: its record is taken back, the registration it made is removed when it is ours, and nothing it found is reported.
//  * After a load. The registered extension's own path is looked at (it must be the staged folder), and the copy is read back once more; a copy that is not what was approved is
//    removed and the mod turned off. If Chromium keeps the registration off after all (it has its own reasons) that is its answer for the generation: it is told to the person and
//    not asked again until the person's choice or the content changes.
//  * Ids it installed. The engine keeps the extension ids it installed in the Profile. An id Chromium knows in any way that is not in that record is never loaded over, disabled
//    or removed; before any disable or removal the registration that is there now must be inside the staging folder, as well as the id owned. A confirmed uninstall of any kind
//    removes the id from the record.
#ifndef CRESCENT_MODS_ENGINE_H_
#define CRESCENT_MODS_ENGINE_H_

#include <stdint.h>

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
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include <native/core/config/code_trust.h>
#include <native/core/config/loader.h>
#include <native/core/config/mod_manifest.h>
#include <native/core/config/mods_page.h>
#include <native/core/config/mod_stage.h>
#include <native/core/config/mods_state.h>

class PrefRegistrySimple;
class PrefService;

namespace crescent {

namespace config {
class ModRefusalLog;
}

// The Profile's preference: a dictionary from a mod's id to {on, approved, grant, changed, asked} (native/core/config/mods_state.h ModRecord).
inline constexpr char kModsPref[] = "crescent.mods";
// The extension ids this Profile's mods service installed (a dictionary from an extension id to the mod id it was made for). Crescent never touches an extension id that is not
// in it: not to load over it, not to disable it, not to remove it.
inline constexpr char kModsInstalledPref[] = "crescent.mods_installed";
void RegisterModsPrefs(PrefRegistrySimple* registry);

// What the engine needs of the extension system.
class ModsHost {
 public:
  struct Installed {
    Installed();
    Installed(const Installed&);
    Installed& operator=(const Installed&);
    ~Installed();
    bool present = false;  // registered (enabled or not)
    bool enabled = false;
    // Chromium knows the id for this Profile in any way: registered in any state (blocklisted and terminated included), in its extension preferences, on a blocklist. `present`
    // implies it.
    bool known = false;
    base::FilePath path;   // the folder it was loaded from
    // Why Chromium keeps a registered extension turned off, in words (empty when it is on, or when Chromium gave no reason).
    std::string refusal;
  };
  // `extension_id` is empty when the extension did not load, and `error` says why. Run once, later, on the UI sequence.
  using LoadDone = base::OnceCallback<void(const std::string& extension_id, const std::string& error)>;

  virtual ~ModsHost() = default;
  virtual Installed Find(const std::string& extension_id) = 0;
  // Loads the unpacked folder `path`: no file access, no Private-window access, no error dialog. Turned on or not is the engine's to say; the host does not decide.
  virtual void Load(const base::FilePath& path, LoadDone done) = 0;
  virtual void Enable(const std::string& extension_id) = 0;
  virtual void Disable(const std::string& extension_id) = 0;
  virtual void Uninstall(const std::string& extension_id) = 0;
  // What Chromium holds as granted for this id, and gives again when the extension is turned on: permission names and host patterns. A host that keeps nothing says none.
  virtual std::vector<std::string> StoredGrants(const std::string& extension_id);
};

struct ModsEngineOptions {
  ModsEngineOptions();
  ModsEngineOptions(const ModsEngineOptions&);
  ModsEngineOptions& operator=(const ModsEngineOptions&);
  ~ModsEngineOptions();
  base::FilePath config_folder;  // the folder that has mods/
  base::FilePath profile_path;   // the original Profile's folder: the key of the live records (staged_mod_policy.h)
  base::FilePath staging_root;   // <Profile>/Crescent Mods
  bool regular_profile = true;   // a Private or Guest Profile never loads a mod
  bool safe_mode = false;        // safe mode loads none
};

// What a mod looks like to Settings (row 14) and to the smoke.
struct ModStatus {
  ModStatus();
  ModStatus(const ModStatus&);
  ModStatus& operator=(const ModStatus&);
  ~ModStatus();
  std::string id;            // the mod's id (its folder's name)
  std::string extension_id;  // the id Chromium gives it
  std::string name, version;
  std::vector<config::ModKind> kinds;
  config::ModState state = config::ModState::kOff;
  std::string status;    // the words under its name
  std::string reason;    // why it cannot load, when it cannot
  std::string hash;      // the content hash read now, when valid
  std::string approved;  // the content hash the person turned on
  std::string changed;   // the content hash read now, when it is not what was approved
  bool on = false;       // the person's choice
  bool running = false;  // registered and enabled, from its staged copy
};

class ModsEngine {
 public:
  using TurnOnDone = base::OnceCallback<void(bool ok, const std::string& refusal)>;

  // `prefs` and `host` outlive the engine. `blocking_runner` is one sequence, which may block.
  ModsEngine(ModsEngineOptions options, PrefService* prefs, ModsHost* host, scoped_refptr<base::SequencedTaskRunner> blocking_runner);
  ModsEngine(const ModsEngine&) = delete;
  ModsEngine& operator=(const ModsEngine&) = delete;
  ~ModsEngine();

  // Reads mods/ again and carries out what it finds. Scans never overlap: one asked for during another follows it.
  void Rescan();
  // The same, and `done` runs after a scan that began after this call has been carried out.
  void RescanThen(base::OnceClosure done);

  // The one way a mod is turned on. `shown_hash` is the content hash the person was shown; the mod is read again first, and it is refused when what is there now is not that
  // (or is not valid, or has no staged copy). `shown_grants` is StoredGrantsOf as it was when they were asked: more than that stored now refuses it too. `done` says which.
  void TurnOn(const std::string& mod_id, const std::string& shown_hash, std::vector<std::string> shown_grants, TurnOnDone done);
  // What Chromium holds as granted for the mod's extension id in this Profile (ModsHost::StoredGrants).
  std::vector<std::string> StoredGrantsOf(const std::string& mod_id);
  // The person allowed `permissions` (history ones) in Crescent's window for the content `shown_hash`: kept with the mod's record until it is turned off or runs other content.
  // Refused when the mod is not on with exactly that content, is held, or `turn_on` is not GenerationOf now (it was turned off or on since the question). The mod goes on
  // running as it was.
  bool GrantHistory(const std::string& mod_id, const std::string& shown_hash, uint64_t turn_on, const std::vector<std::string>& permissions);
  // The history permissions the person allowed for the content `hash` of the mod; none when it is not on with it.
  std::vector<std::string> GrantedHistoryOf(const std::string& mod_id, const std::string& hash) const;
  // Turns a mod off (what was approved stays on record), and unloads it.
  void TurnOff(const std::string& mod_id, base::OnceClosure done);

  // Turns the mod off in every Profile that has an engine now (each Profile keeps its own record of what is on). For the approval of a copy of a mod that may be the one that is on
  // in a Profile: what is on stays on only while its copy is the approved one, and a copy approved by a person is a new decision, so it starts off. A Profile that is not
  // loaded is not reached; it keeps its own record, and decides on its own at its first scan (row 13's rule for a mod that changed). UI thread, as the engines are.
  static void TurnOffInAllEngines(const std::string& mod_id);

  // The approval of a copy of a mod is under way (or could not be settled): the mod is turned off in every engine that is alive, every engine made while a hold lasts turns it
  // off as it starts, and TurnOn refuses it. There are two holds (config::ModHolds). HoldOff takes the one of the approval under way, and ReleaseHold ends it (the prompt does
  // it when the approval ends); with `record_left` the other one starts, which only SettleHolds ends, with what a recovery found. A Profile that is not loaded when an
  // approval ends keeps whatever its own record says; if the files came out the same bytes as before, they are still approved and on, and if not, row 13's rule turns it off.
  static void HoldOff(const std::string& mod_id);
  static void ReleaseHold(const std::string& mod_id, bool record_left);
  static void SettleHolds(const std::vector<std::string>& stuck, bool whole);
  static bool IsHeld(const std::string& mod_id);

  // The engine of the Profile whose folder is `profile_path`, or null. The caller asks only for a regular Profile (a Private window's Profile has the same folder).
  // For the views and the control channel, which do not depend on the mods service.
  static ModsEngine* ForProfile(const base::FilePath& profile_path);

  // What Settings > Mods is given of every mod (mods_page.h), by id.
  std::vector<config::ModPageFacts> PageFacts() const;
  // The same mods for config-status.json (`mods`), as `profile`'s; `refusals` may be null.
  std::vector<config::ModStatusEntry> StatusEntries(const std::string& profile, const config::ModRefusalLog* refusals) const;
  // Like SetChangedCallback, for any number of listeners, each until it drops what it got.
  base::CallbackListSubscription AddChangedCallback(base::RepeatingClosure callback);

  // Turns off every mod that is registered from this Profile's staged copies (without recording anything): for a run that may not load mods (safe mode), at startup, where
  // Chromium has loaded what it remembered.
  void UnloadAll();

  // Something other than this engine changed an extension (the host calls this from Chromium's registry events, for every extension). Ignores what the engine itself is doing,
  // and every extension that has no mod's id.
  void OnExtensionEvent(config::OutsideEvent event, const std::string& extension_id, const base::FilePath& path);

  // A scan has been carried out, and mods/ was known (not an unreadable config folder).
  bool has_scan() const { return have_scan_; }
  // Why the last scan could not read mods/ (empty when it could).
  const std::string& scan_problem() const { return scan_problem_; }
  // Every mod that is in mods/ or has a record, by id. Empty before the first scan.
  std::vector<ModStatus> Statuses() const;
  const ModStatus* StatusOf(const std::string& mod_id) const;
  // What the engine keeps of a mod, as the Profile's preference holds it.
  std::optional<config::ModRecord> RecordOf(const std::string& mod_id) const;
  // The folder of the staged copy of a mod's content (it may not be there).
  base::FilePath StagedPathOf(const std::string& mod_id, const std::string& hash) const;
  // True while a scan, a load or a read-back is under way.
  bool Busy() const;
  // A scan, a load or a check of one is under way. Unlike Busy, not the sweep of old staged copies, which ends without telling anybody.
  bool Loading() const;
  // `callback` runs after the statuses changed.
  void SetChangedCallback(base::RepeatingClosure callback);
  // Whether the engine installed this extension id for the Profile (it is in the Profile's record).
  bool IsInstalledByEngine(const std::string& extension_id) const;
  // The generation of a mod (see above).
  uint64_t GenerationOf(const std::string& mod_id) const;
  // For the smoke: runs on the blocking sequence, just before a staged copy is read back for a load.
  void SetBeforeVerifyForTesting(base::RepeatingClosure callback);

 private:
  struct ScanResult;
  // One load or enable that is under way, or one that is running: what it is of.
  struct Attempt {
    Attempt();
    Attempt(const Attempt&);
    Attempt& operator=(const Attempt&);
    ~Attempt();
    uint64_t id = 0;     // told by every step of the attempt: one that is not the mod's attempt under way is ignored
    std::string folder;  // the staged folder
    std::string hash;    // its content hash
    uint64_t generation = 0;
    bool enable_only = false;  // the extension is registered from this folder already and only has to be turned on
    config::StagedCopySpec spec;  // what the copy is to hold, as read: the read-backs compare with it
  };

  static std::unique_ptr<ScanResult> ScanOnDisk(base::FilePath config_folder, base::FilePath staging_root, std::vector<std::string> also_read);
  void StartScan();
  void OnScanned(std::unique_ptr<ScanResult> result);
  void Reconcile(bool may_sweep);
  void ReconcileMod(const std::string& id, const config::ScannedMod* scanned, std::map<std::string, std::set<std::string>>* keep);
  void EnsureLoaded(const std::string& id, const std::string& extension_id, const config::ScannedMod& scanned, const ModsHost::Installed& installed, bool ours);
  void OnPrepared(const std::string& id, const std::string& extension_id, uint64_t attempt_id, const std::string& problem);
  void OnLoaded(const std::string& id, const std::string& extension_id, uint64_t attempt_id, const std::string& actual_id, const std::string& error);
  void OnChecked(const std::string& id, const std::string& extension_id, uint64_t attempt_id, const std::string& problem);
  std::optional<Attempt> TakeAttempt(const std::string& id, uint64_t attempt_id);
  void DiscardAttempt(const std::string& id, const std::string& extension_id, const Attempt& attempt, bool registered_by_it);
  void NoteRefusal(const std::string& id, const std::string& extension_id, const Attempt& attempt);
  void Finish();
  void NotifyChanged();
  bool IsCurrent(const std::string& mod_id, const Attempt& attempt) const;
  void Bump(const std::string& mod_id);
  void FinishTurnOn(const std::string& mod_id, const std::string& shown_hash, const std::vector<std::string>& shown_grants, uint64_t revision, TurnOnDone done);
  void VerifyApproved(const std::string& mod_id);
  void OnVerified(const std::string& mod_id, const std::string& approved, const std::string& problem);
  void DisableGuarded(const std::string& extension_id);
  void UninstallGuarded(const std::string& extension_id);
  void RememberInstalled(const std::string& extension_id, const std::string& mod_id);
  void ForgetInstalled(const std::string& extension_id);
  bool UnderStaging(const base::FilePath& path, const std::string& mod_id) const;
  const base::FilePath& Root() const;
  void StoreRecord(const std::string& id, bool keep, const config::ModRecord& record);
  config::ModRead ReadOf(const std::string& mod_id, const config::ScannedMod* scanned) const;
  const config::ScannedMod* Scanned(const std::string& mod_id) const;
  // The mod an owned extension id was installed for (empty when this Profile did not install the id).
  std::string OwnedModOf(const std::string& extension_id) const;

  ModsEngineOptions options_;
  raw_ptr<PrefService> prefs_;
  raw_ptr<ModsHost> host_;
  scoped_refptr<base::SequencedTaskRunner> runner_;
  base::FilePath canonical_root_;  // the staging root as the file system names it (what Chromium reports for a loaded extension's path); empty before the first scan
  config::ModsScan scan_;
  bool have_scan_ = false;
  std::string scan_problem_;
  bool scanning_ = false;
  bool rescan_ = false;
  std::vector<base::OnceClosure> queued_;   // asked for while a scan runs: they follow the next scan
  std::vector<base::OnceClosure> running_;  // asked for before the scan that is running
  bool reconciling_ = false;
  bool reconcile_again_ = false;
  bool sweep_after_ = false;
  std::set<std::string> guarded_;      // extension ids the engine is changing now: their events are its own
  // mod id -> the one operation under way for it (its copy is being read back, the installer is working, or the registered copy is being read back after the load). While there
  // is one, nothing else is started for the mod.
  std::map<std::string, Attempt> loading_;
  uint64_t next_attempt_ = 1;
  std::map<std::string, uint64_t> request_;  // mod id -> the number of the latest turn-on or turn-off asked of it (a turn-on carries out only while it is the latest)
  // mod id -> (generation, why) when Chromium kept a registration turned off after the record authorized it: not asked again for that generation.
  std::map<std::string, std::pair<uint64_t, std::string>> refused_;
  std::set<std::string> verifying_;    // mod ids whose staged copy is being read back
  std::map<std::string, Attempt> registered_;  // mod id -> what the engine loaded and that is registered now: (staged folder, content hash, generation)
  std::map<std::string, uint64_t> generation_;  // mod id -> its generation
  std::map<std::string, int> verify_failures_;  // mod id -> how many times in a row its copy was not what was approved when it was read back for a load
  base::RepeatingClosure before_verify_;
  std::map<std::string, std::string> failed_loads_;   // mod id -> the staged folder that would not load (not tried again until the content or the person's choice changes)
  std::map<std::string, std::string> load_problems_;  // mod id -> why, in words
  std::map<std::string, std::string> tampered_;       // mod id -> what was found wrong with its running copy
  std::map<std::string, ModStatus> statuses_;
  int sweeps_pending_ = 0;
  base::RepeatingClosure changed_;
  base::RepeatingClosureList listeners_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ModsEngine> weak_factory_{this};
};

// ---- What the turn-on prompt and "Show files" read (they block) ----

// The turn-on prompt of mods/<mod_id> as it is now: `record` is what the Profile keeps of it, `stored` is StoredGrantsOf. The view's hash is the only content the prompt's button
// may turn on, and its `stored` goes back to TurnOn.
config::ModTurnOnView ReadTurnOnView(const base::FilePath& config_folder, const std::string& mod_id, const std::optional<config::ModRecord>& record,
                                     const std::vector<std::string>& stored);

struct ModFilesView {
  ModFilesView();
  ModFilesView(const ModFilesView&);
  ModFilesView& operator=(const ModFilesView&);
  ~ModFilesView();
  bool ok = false;
  std::string error;  // when not ok
  std::string name;
  std::vector<config::ApprovalFileText> files;  // whole, under the rules of the approval window
  size_t files_not_shown = 0;
};
ModFilesView ReadModFiles(const base::FilePath& config_folder, const std::string& mod_id);

}  // namespace crescent

#endif  // CRESCENT_MODS_ENGINE_H_
