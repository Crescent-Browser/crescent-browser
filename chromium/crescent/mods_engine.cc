// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mods_engine.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <utility>

#include "base/check.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/values.h"
#include "crescent/staged_mod_policy.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"

namespace crescent {

namespace {

constexpr char kOnKey[] = "on";
constexpr char kApprovedKey[] = "approved";
constexpr char kGrantKey[] = "grant";
constexpr char kChangedKey[] = "changed";

// Where Chromium lays out what the engine stages: <root>/<mod id>/<64 hex digits>.
bool LooksLikeHash(const std::string& name) {
  return name.size() == 64 && std::all_of(name.begin(), name.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace

void RegisterModsPrefs(PrefRegistrySimple* registry) {
  registry->RegisterDictionaryPref(kModsPref);
  registry->RegisterDictionaryPref(kModsInstalledPref);
}

ModsHost::Installed::Installed() = default;
ModsHost::Installed::Installed(const Installed&) = default;
ModsHost::Installed& ModsHost::Installed::operator=(const Installed&) = default;
ModsHost::Installed::~Installed() = default;

ModsEngineOptions::ModsEngineOptions() = default;
ModsEngineOptions::ModsEngineOptions(const ModsEngineOptions&) = default;
ModsEngineOptions& ModsEngineOptions::operator=(const ModsEngineOptions&) = default;
ModsEngineOptions::~ModsEngineOptions() = default;

ModStatus::ModStatus() = default;
ModStatus::ModStatus(const ModStatus&) = default;
ModStatus& ModStatus::operator=(const ModStatus&) = default;
ModStatus::~ModStatus() = default;

ModsEngine::Attempt::Attempt() = default;
ModsEngine::Attempt::Attempt(const Attempt&) = default;
ModsEngine::Attempt& ModsEngine::Attempt::operator=(const Attempt&) = default;
ModsEngine::Attempt::~Attempt() = default;

struct ModsEngine::ScanResult {
  config::ModsScan scan;
  base::FilePath canonical_root;
};

namespace {

// Every engine that is alive, for the one thing that has to reach all of them (TurnOffInAllEngines). Used on the sequence the engines are made on, the browser's UI thread.
std::vector<raw_ptr<ModsEngine>>& LiveEngines() {
  static base::NoDestructor<std::vector<raw_ptr<ModsEngine>>> engines;
  return *engines;
}

// The mods whose approval is under way, by id (HoldOff).
std::set<std::string>& HeldMods() {
  static base::NoDestructor<std::set<std::string>> held;
  return *held;
}

}  // namespace

ModsEngine::ModsEngine(ModsEngineOptions options, PrefService* prefs, ModsHost* host, scoped_refptr<base::SequencedTaskRunner> blocking_runner)
    : options_(std::move(options)), prefs_(prefs), host_(host), runner_(std::move(blocking_runner)), canonical_root_(options_.staging_root) {
  LiveEngines().push_back(this);
  // An approval of a mod is under way: this engine starts with the mod off, whatever its own record says.
  const std::set<std::string> held = HeldMods();
  for (const std::string& mod_id : held) TurnOff(mod_id, base::OnceClosure());
}

ModsEngine::~ModsEngine() {
  std::erase(LiveEngines(), this);
  ForgetStagedMods(options_.profile_path);
}

// static
void ModsEngine::TurnOffInAllEngines(const std::string& mod_id) {
  // A copy: turning a mod off may change what is alive.
  const std::vector<raw_ptr<ModsEngine>> engines = LiveEngines();
  for (const raw_ptr<ModsEngine>& engine : engines) engine->TurnOff(mod_id, base::OnceClosure());
}

// static
void ModsEngine::HoldOff(const std::string& mod_id) {
  HeldMods().insert(mod_id);
  TurnOffInAllEngines(mod_id);
}

// static
void ModsEngine::ReleaseHold(const std::string& mod_id) {
  HeldMods().erase(mod_id);
}

// static
bool ModsEngine::IsHeld(const std::string& mod_id) {
  return HeldMods().contains(mod_id);
}

void ModsEngine::SetBeforeVerifyForTesting(base::RepeatingClosure callback) { before_verify_ = std::move(callback); }

// ---- The ids this Profile installed ----

bool ModsEngine::IsInstalledByEngine(const std::string& extension_id) const { return prefs_->GetDict(kModsInstalledPref).FindString(extension_id) != nullptr; }

std::string ModsEngine::OwnedModOf(const std::string& extension_id) const {
  const std::string* mod = prefs_->GetDict(kModsInstalledPref).FindString(extension_id);
  return mod ? *mod : std::string();
}

void ModsEngine::RememberInstalled(const std::string& extension_id, const std::string& mod_id) {
  if (const std::string* known = prefs_->GetDict(kModsInstalledPref).FindString(extension_id); known != nullptr && *known == mod_id) return;
  ScopedDictPrefUpdate update(prefs_.get(), kModsInstalledPref);
  update->Set(extension_id, mod_id);
}

void ModsEngine::ForgetInstalled(const std::string& extension_id) {
  if (!IsInstalledByEngine(extension_id)) return;
  ScopedDictPrefUpdate update(prefs_.get(), kModsInstalledPref);
  update->Remove(extension_id);
}

// ---- Generations ----

uint64_t ModsEngine::GenerationOf(const std::string& mod_id) const {
  const auto found = generation_.find(mod_id);
  return found == generation_.end() ? 0 : found->second;
}

// A new generation of the mod: what was started for the old one is not wanted any more, and the live record of the old one is taken back (staged_mod_policy.h). The generation
// is the revision of what the person wants of the mod: every change of on or off, of the content that was approved, and every removal starts one.
void ModsEngine::Bump(const std::string& mod_id) {
  ++generation_[mod_id];
  RevokeStagedMod(options_.profile_path, config::ModExtensionId(mod_id));
}

bool ModsEngine::IsCurrent(const std::string& mod_id, const Attempt& attempt) const { return attempt.generation == GenerationOf(mod_id); }

void ModsEngine::SetChangedCallback(base::RepeatingClosure callback) { changed_ = std::move(callback); }

const base::FilePath& ModsEngine::Root() const { return canonical_root_; }

base::FilePath ModsEngine::StagedPathOf(const std::string& mod_id, const std::string& hash) const { return Root().AppendASCII(mod_id).AppendASCII(hash); }

bool ModsEngine::UnderStaging(const base::FilePath& path, const std::string& mod_id) const {
  return !path.empty() && path.DirName() == Root().AppendASCII(mod_id) && LooksLikeHash(path.BaseName().AsUTF8Unsafe());
}

bool ModsEngine::Busy() const { return scanning_ || !loading_.empty() || !verifying_.empty() || sweeps_pending_ > 0; }

// ---- What the Profile keeps ----

std::optional<config::ModRecord> ModsEngine::RecordOf(const std::string& mod_id) const {
  const base::DictValue* entry = prefs_->GetDict(kModsPref).FindDict(mod_id);
  if (!entry) return std::nullopt;
  config::ModRecord record;
  record.on = entry->FindBool(kOnKey).value_or(false);
  if (const std::string* approved = entry->FindString(kApprovedKey)) record.approved = *approved;
  if (const std::string* grant = entry->FindString(kGrantKey)) record.grant = *grant;
  if (const std::string* changed = entry->FindString(kChangedKey)) record.changed = *changed;
  return record;
}

void ModsEngine::StoreRecord(const std::string& id, bool keep, const config::ModRecord& record) {
  const std::optional<config::ModRecord> before = RecordOf(id);
  if (!keep || record.Empty()) {
    if (!before.has_value()) return;
    Bump(id);
    ScopedDictPrefUpdate update(prefs_.get(), kModsPref);
    update->Remove(id);
    return;
  }
  if (before.has_value() && *before == record) return;
  // Turned on, turned off, or another content approved: a new generation.
  if (!before.has_value() || before->on != record.on || before->approved != record.approved) Bump(id);
  ScopedDictPrefUpdate update(prefs_.get(), kModsPref);
  base::DictValue entry;
  entry.Set(kOnKey, record.on);
  entry.Set(kApprovedKey, record.approved);
  entry.Set(kGrantKey, record.grant);
  entry.Set(kChangedKey, record.changed);
  update->Set(id, std::move(entry));
}

// ---- Scanning ----

// static
std::unique_ptr<ModsEngine::ScanResult> ModsEngine::ScanOnDisk(base::FilePath config_folder, base::FilePath staging_root, std::vector<std::string> also_read) {
  auto result = std::make_unique<ScanResult>();
  // What Chromium reports as a loaded extension's folder is the real path: the staging root is named that way from here on, so that paths compare.
  const base::FilePath real_parent = base::MakeAbsoluteFilePath(staging_root.DirName());
  result->canonical_root = real_parent.empty() ? staging_root : real_parent.Append(staging_root.BaseName());
  result->scan = config::ScanMods(config_folder.AsUTF8Unsafe(), result->canonical_root.AsUTF8Unsafe(), also_read);
  return result;
}

void ModsEngine::Rescan() { RescanThen(base::OnceClosure()); }

void ModsEngine::RescanThen(base::OnceClosure done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (done) queued_.push_back(std::move(done));
  if (scanning_) {
    rescan_ = true;
    return;
  }
  StartScan();
}

void ModsEngine::StartScan() {
  scanning_ = true;
  rescan_ = false;
  running_ = std::move(queued_);
  queued_.clear();
  // A mod that the Profile keeps something of, or that is staged, is looked at by its name whatever the listing of mods/ says: a listing that was cut short must not hide it.
  std::set<std::string> also;
  for (const auto [key, value] : prefs_->GetDict(kModsPref)) {
    (void)value;
    also.insert(key);
  }
  for (const config::ScannedMod& mod : scan_.mods) {
    if (!mod.staged_path.empty()) also.insert(mod.folder);
  }
  runner_->PostTaskAndReplyWithResult(FROM_HERE,
                                      base::BindOnce(&ModsEngine::ScanOnDisk, options_.config_folder, options_.staging_root, std::vector<std::string>(also.begin(), also.end())),
                                      base::BindOnce(&ModsEngine::OnScanned, weak_factory_.GetWeakPtr()));
}

void ModsEngine::OnScanned(std::unique_ptr<ScanResult> result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  scanning_ = false;
  if (result->scan.Known()) {
    scan_ = std::move(result->scan);
    canonical_root_ = result->canonical_root;
    have_scan_ = true;
    scan_problem_.clear();
  } else {
    // Nothing is known of mods/ (the config folder is not there, or mods/ could not be opened): what was known stays, and nothing is taken to be gone.
    scan_problem_ = result->scan.mods_problem;
  }
  const bool another = rescan_ || !queued_.empty();
  if (have_scan_ && scan_problem_.empty()) Reconcile(/*may_sweep=*/!another);
  std::vector<base::OnceClosure> done = std::move(running_);
  running_.clear();
  for (base::OnceClosure& callback : done) std::move(callback).Run();
  if (another) StartScan();
  if (changed_) changed_.Run();
}

// ---- Reading what was scanned ----

const config::ScannedMod* ModsEngine::Scanned(const std::string& mod_id) const {
  for (const config::ScannedMod& mod : scan_.mods) {
    if (mod.folder == mod_id) return &mod;
  }
  return nullptr;
}

config::ModRead ModsEngine::ReadOf(const std::string& mod_id, const config::ScannedMod* scanned) const {
  config::ModRead read;
  if (!scanned) {
    // Not in a mods/ that was read whole: gone. In one that was not looked at whole, nothing is known of it, unless it was asked for by name and found not to be there.
    const bool gone = !scan_.incomplete || scan_.absent.contains(mod_id);
    read.kind = gone ? config::ModReadKind::kGone : config::ModReadKind::kUnreadable;
    if (!gone) read.reason = "mods/ was not looked at whole";
    return read;
  }
  read.reason = scanned->reason;
  switch (scanned->kind) {
    case config::ScanKind::kValid:
      read.kind = config::ModReadKind::kValid;
      read.hash = scanned->hash;
      read.permissions_hash = scanned->permissions_hash;
      read.staged_ok = !scanned->staged_path.empty();
      read.stage_error = scanned->stage_error;
      break;
    case config::ScanKind::kInvalid:
      read.kind = config::ModReadKind::kInvalid;
      break;
    case config::ScanKind::kNeedsNewer:
      read.kind = config::ModReadKind::kNeedsNewer;
      break;
    case config::ScanKind::kUnreadable:
      read.kind = config::ModReadKind::kUnreadable;
      break;
  }
  return read;
}

// ---- Carrying out the decisions ----

void ModsEngine::Reconcile(bool may_sweep) {
  if (reconciling_) {
    // The host's own calls may bring events back at once: they are folded into one more pass.
    reconcile_again_ = true;
    sweep_after_ = sweep_after_ || may_sweep;
    return;
  }
  reconciling_ = true;
  bool sweep = may_sweep;
  do {
    reconcile_again_ = false;
    std::set<std::string> ids;
    for (const config::ScannedMod& mod : scan_.mods) ids.insert(mod.folder);
    for (const auto [key, value] : prefs_->GetDict(kModsPref)) {
      (void)value;
      ids.insert(key);
    }
    std::map<std::string, std::set<std::string>> keep;
    for (const std::string& id : ids) ReconcileMod(id, Scanned(id), &keep);
    for (auto it = statuses_.begin(); it != statuses_.end();) {
      // A mod that is not in mods/ and of which the Profile keeps nothing is gone: it is not listed.
      const bool gone = !ids.contains(it->first) || (Scanned(it->first) == nullptr && !RecordOf(it->first).has_value());
      it = gone ? statuses_.erase(it) : std::next(it);
    }
    if (sweep_after_) sweep = true;
    sweep_after_ = false;
    if (sweep && !reconcile_again_ && !scan_.incomplete && loading_.empty()) {
      ++sweeps_pending_;
      runner_->PostTaskAndReplyWithResult(
          FROM_HERE, base::BindOnce([](std::string root, std::map<std::string, std::set<std::string>> kept) {
            std::vector<std::string> problems;
            config::SweepStagedMods(root, kept, &problems);
            return problems;
          }, Root().AsUTF8Unsafe(), std::move(keep)),
          base::BindOnce([](base::WeakPtr<ModsEngine> engine, std::vector<std::string> problems) {
            for (const std::string& problem : problems) LOG(WARNING) << "Crescent mods: " << problem;
            if (engine) --engine->sweeps_pending_;
          }, weak_factory_.GetWeakPtr()));
    }
  } while (reconcile_again_);
  reconciling_ = false;
}

void ModsEngine::ReconcileMod(const std::string& id, const config::ScannedMod* scanned, std::map<std::string, std::set<std::string>>* keep) {
  const std::string extension_id = config::ModExtensionId(id);
  const config::ModRead read = ReadOf(id, scanned);
  const std::optional<config::ModRecord> before = RecordOf(id);
  const ModsHost::Installed installed = host_->Find(extension_id);
  // Ours: this Profile installed the id, and what is registered now is a copy in the staging folder. Anything else that has the id is somebody else's, and is never touched.
  const bool ours = installed.present && IsInstalledByEngine(extension_id) && UnderStaging(installed.path, id);
  config::ModEnvironment environment;
  environment.regular_profile = options_.regular_profile;
  environment.safe_mode = options_.safe_mode;
  environment.running = installed.present && installed.enabled && ours;
  config::ModDecision decision = config::DecideMod(before.has_value() ? &*before : nullptr, read, environment);
  StoreRecord(id, decision.keep_record, decision.record);

  // What stays on disk: the content that was read now, and the content a registered copy of this mod runs from (the old one stays until a new one is loaded).
  if (read.kind == config::ModReadKind::kValid && read.staged_ok) (*keep)[id].insert(read.hash);
  if (ours && !decision.remove_staged) (*keep)[id].insert(installed.path.BaseName().AsUTF8Unsafe());

  ModStatus status;
  status.id = id;
  status.extension_id = extension_id;
  if (scanned) {
    status.name = scanned->name;
    status.version = scanned->version;
    status.kinds = scanned->kinds;
  }
  status.hash = read.hash;
  status.reason = read.kind == config::ModReadKind::kValid ? read.stage_error : read.reason;
  status.state = decision.state;
  status.status = decision.status;
  status.on = decision.record.on;
  status.approved = decision.record.approved;
  status.changed = decision.record.changed;

  if (decision.uninstall) {
    if (ours) UninstallGuarded(extension_id);
    load_problems_.erase(id);
    failed_loads_.erase(id);
    registered_.erase(id);
    verify_failures_.erase(id);
  } else if (decision.want_loaded && scanned) {
    EnsureLoaded(id, extension_id, *scanned, installed, ours);
  } else if (decision.unload && ours && installed.enabled) {
    DisableGuarded(extension_id);
  }

  const ModsHost::Installed now = host_->Find(extension_id);
  status.running = now.present && now.enabled && UnderStaging(now.path, id) && IsInstalledByEngine(extension_id);
  // A mod that is on and should run, and does not: say why, in the person's words (the person's choice is kept).
  if (decision.want_loaded && !status.running && !decision.uninstall) {
    const auto problem = load_problems_.find(id);
    if (problem != load_problems_.end() && !loading_.contains(id)) {
      status.state = config::ModState::kCannotLoad;
      status.reason = problem->second;
      status.status = "Could not be loaded: " + problem->second;
    }
  }
  if (!decision.want_loaded) load_problems_.erase(id);
  // A copy that was found changed while it ran: the mod was turned off, and the person is told why until they turn it on again.
  const auto tampered = tampered_.find(id);
  if (tampered != tampered_.end() && !decision.record.on && !decision.uninstall) {
    status.state = config::ModState::kCannotLoad;
    status.reason = tampered->second;
    status.status = "Turned off: its copy in this Profile was changed (" + tampered->second + ")";
  }
  if (decision.uninstall) tampered_.erase(id);
  statuses_[id] = std::move(status);
}

// What the engine does to Chromium's extensions, one place each. None of them touches an id that this Profile did not install, and none of them touches a registration that is
// not inside this Profile's staging folder (looked up again at the moment of the call): such an extension is somebody else's, whatever its id.
void ModsEngine::DisableGuarded(const std::string& extension_id) {
  if (!IsInstalledByEngine(extension_id)) return;
  const ModsHost::Installed now = host_->Find(extension_id);
  if (!now.present || !UnderStaging(now.path, OwnedModOf(extension_id))) return;
  guarded_.insert(extension_id);
  host_->Disable(extension_id);
  guarded_.erase(extension_id);
}

void ModsEngine::UninstallGuarded(const std::string& extension_id) {
  if (!IsInstalledByEngine(extension_id)) return;
  RevokeStagedMod(options_.profile_path, extension_id);
  const ModsHost::Installed now = host_->Find(extension_id);
  if (!now.present) {
    ForgetInstalled(extension_id);
    return;
  }
  if (!UnderStaging(now.path, OwnedModOf(extension_id))) return;
  guarded_.insert(extension_id);
  host_->Uninstall(extension_id);
  guarded_.erase(extension_id);
  if (!host_->Find(extension_id).present) ForgetInstalled(extension_id);
}

void ModsEngine::EnsureLoaded(const std::string& id, const std::string& extension_id, const config::ScannedMod& scanned, const ModsHost::Installed& installed, bool ours) {
  if (scanned.staged_path.empty()) return;  // DecideMod does not want a mod loaded whose copy is not there; defence in depth
  const base::FilePath staged = base::FilePath::FromUTF8Unsafe(scanned.staged_path);
  // It would not load from this copy, and nothing has changed since (what it said is kept).
  const auto failed = failed_loads_.find(id);
  if (failed != failed_loads_.end() && failed->second == staged.value()) return;
  // Before anything is written to Chromium: an id that Chromium knows in any way and that this Profile did not install is somebody else's, and the mod does not load over it.
  if ((installed.known && !IsInstalledByEngine(extension_id)) || (installed.present && !ours)) {
    load_problems_[id] = "another extension already has this mod's id";
    return;
  }
  const uint64_t generation = GenerationOf(id);
  // What is registered is this mod, of this content, from this folder, of this generation (all four): it only has to be on. Anything else is loaded again, from the copy.
  const auto run = registered_.find(id);
  const bool current = installed.present && run != registered_.end() && run->second.generation == generation && run->second.folder == staged.value() &&
                       run->second.hash == scanned.hash && installed.path == staged;
  if (current && installed.enabled) return;
  // One operation at a time for a mod: while a load, an enable or a check of its copy is under way nothing else is started for it (Reconcile runs again when it ends).
  if (loading_.contains(id)) return;
  // Chromium refused it for this generation, with a live record: it is not asked again until the person's choice changes (a new generation) or the content does.
  const auto refused = refused_.find(id);
  if (refused != refused_.end() && refused->second.first == generation) return;
  Attempt attempt;
  attempt.id = next_attempt_++;
  attempt.folder = staged.value();
  attempt.hash = scanned.hash;
  attempt.generation = generation;
  attempt.enable_only = current;
  attempt.spec = scanned.spec;
  loading_[id] = attempt;
  // The copy is read back and compared with what was approved, off the UI sequence, immediately before the record is made.
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](base::RepeatingClosure before, std::string root, std::string mod, std::string hash, config::StagedCopySpec spec) {
        if (before) before.Run();
        return config::VerifyStagedMod(root, mod, hash, spec);
      }, before_verify_, Root().AsUTF8Unsafe(), id, scanned.hash, scanned.spec),
      base::BindOnce(&ModsEngine::OnPrepared, weak_factory_.GetWeakPtr(), id, extension_id, attempt.id));
}

// The attempt `attempt_id` of the mod is the one under way (and not an earlier one that was finished with); returns it, or nullopt.
std::optional<ModsEngine::Attempt> ModsEngine::TakeAttempt(const std::string& id, uint64_t attempt_id) {
  const auto found = loading_.find(id);
  if (found == loading_.end() || found->second.id != attempt_id) return std::nullopt;
  Attempt attempt = found->second;
  loading_.erase(found);
  return attempt;
}

// An attempt that is not wanted any more (its generation is not the mod's): its live record is taken back if it is still its own, and the registration that it made is removed, when
// it is ours (the id is one this Profile installed, it is registered from this attempt's folder, and that folder is inside the staging folder). What it found is never reported:
// a failure of an attempt that is not current says nothing of the mod now.
void ModsEngine::DiscardAttempt(const std::string& id, const std::string& extension_id, const Attempt& attempt, bool registered_by_it) {
  RevokeStagedModOfGeneration(options_.profile_path, extension_id, attempt.generation);
  if (!registered_by_it) {
    if (!host_->Find(extension_id).known) ForgetInstalled(extension_id);
    return;
  }
  const ModsHost::Installed now = host_->Find(extension_id);
  if (now.present && IsInstalledByEngine(extension_id) && now.path == base::FilePath::FromUTF8Unsafe(attempt.folder) && UnderStaging(now.path, id)) {
    registered_.erase(id);
    UninstallGuarded(extension_id);
  }
}

void ModsEngine::Finish() {
  Reconcile(/*may_sweep=*/!scanning_);
  if (changed_) changed_.Run();
}

void ModsEngine::OnPrepared(const std::string& id, const std::string& extension_id, uint64_t attempt_id, const std::string& problem) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::optional<Attempt> taken = TakeAttempt(id, attempt_id);
  if (!taken.has_value()) return;
  const Attempt& attempt = *taken;
  if (!IsCurrent(id, attempt)) {
    // Turned off, or changed, or removed, while the copy was being read: that is not what is wanted now, and nothing was started.
    Finish();
    return;
  }
  const base::FilePath staged = base::FilePath::FromUTF8Unsafe(attempt.folder);
  if (!problem.empty()) {
    // The copy is not what was approved: no record is made. It is read and made again from the folder; if it is still not right the second time, it is left.
    load_problems_[id] = "its copy in this Profile is not what was read (" + problem + ")";
    if (++verify_failures_[id] >= 2) {
      failed_loads_[id] = attempt.folder;
    } else {
      Rescan();
    }
    Reconcile(/*may_sweep=*/false);
    if (changed_) changed_.Run();
    return;
  }
  verify_failures_.erase(id);
  // The copy is as it was approved: the live record is made, and stays while this generation is the mod's. It answers every question Chromium asks about exactly this extension.
  StagedModRecord record;
  record.extension_id = extension_id;
  record.folder = staged;
  record.hash = attempt.hash;
  record.generation = attempt.generation;
  if (!AuthorizeStagedMod(options_.profile_path, record)) {
    failed_loads_[id] = attempt.folder;
    load_problems_[id] = "its copy is not where Crescent keeps its copies";
    Reconcile(/*may_sweep=*/false);
    if (changed_) changed_.Run();
    return;
  }
  if (attempt.enable_only) {
    // It is registered from this very copy, of this generation, and is not on (Chromium kept it off when it started, or it was turned off): it is turned on, after the read-back.
    const ModsHost::Installed now = host_->Find(extension_id);
    const bool same = now.present && IsInstalledByEngine(extension_id) && now.path == staged && UnderStaging(now.path, id);
    if (!same) {
      RevokeStagedModOfGeneration(options_.profile_path, extension_id, attempt.generation);
    } else if (!now.enabled) {
      guarded_.insert(extension_id);
      host_->Enable(extension_id);
      guarded_.erase(extension_id);
      NoteRefusal(id, extension_id, attempt);
    }
    Finish();
    return;
  }
  // Recorded before Chromium is called: from here the id is one this Profile installed (a crash in between leaves a record of an id nothing has).
  RememberInstalled(extension_id, id);
  loading_[id] = attempt;
  guarded_.insert(extension_id);
  host_->Load(staged, base::BindOnce(&ModsEngine::OnLoaded, weak_factory_.GetWeakPtr(), id, extension_id, attempt.id));
}

// After a load or an enable that the record authorized: if Chromium still keeps the extension off (it has its own reasons), that is its answer for this generation. It is told to the
// person, and not asked again until the person's choice or the content changes.
void ModsEngine::NoteRefusal(const std::string& id, const std::string& extension_id, const Attempt& attempt) {
  const ModsHost::Installed now = host_->Find(extension_id);
  if (!now.present) return;
  if (now.enabled) {
    refused_.erase(id);
    failed_loads_.erase(id);
    load_problems_.erase(id);
    return;
  }
  const std::string reason = now.refusal.empty() ? std::string("no reason was given") : now.refusal;
  refused_[id] = {attempt.generation, reason};
  load_problems_[id] = "Chromium kept it turned off (" + reason + ")";
}

void ModsEngine::OnLoaded(const std::string& id, const std::string& extension_id, uint64_t attempt_id, const std::string& actual_id, const std::string& error) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  guarded_.erase(extension_id);
  const std::optional<Attempt> taken = TakeAttempt(id, attempt_id);
  if (!taken.has_value()) return;
  const Attempt& attempt = *taken;
  if (!IsCurrent(id, attempt)) {
    // The mod was turned off, or changed, or removed, while Chromium was loading it: that load is of an older generation. What it made is removed (if it is ours) and never enabled,
    // and nothing it reports counts.
    DiscardAttempt(id, extension_id, attempt, /*registered_by_it=*/actual_id == extension_id);
    Finish();
    return;
  }
  const base::FilePath staged = base::FilePath::FromUTF8Unsafe(attempt.folder);
  if (actual_id.empty() || actual_id != extension_id) {
    // Chromium did not load it, or gave it another id than the key says (the key was not taken): that id is not one this Profile installed, so it is not touched. It is inside the
    // staging folder, so Chromium does not let it be active either.
    failed_loads_[id] = attempt.folder;
    load_problems_[id] = actual_id.empty() ? (error.empty() ? "Chromium would not load it" : error) : "Chromium gave it another extension id than its mod id gives";
    RevokeStagedModOfGeneration(options_.profile_path, extension_id, attempt.generation);
    if (!host_->Find(extension_id).known) ForgetInstalled(extension_id);
    Finish();
    return;
  }
  // What Chromium registered must be this folder: the registered extension's own path is looked at, not what was asked for.
  const ModsHost::Installed now = host_->Find(extension_id);
  if (!now.present || now.path != staged) {
    failed_loads_[id] = attempt.folder;
    load_problems_[id] = now.present ? "Chromium registered it from another folder than its copy" : "Chromium did not keep it";
    RevokeStagedModOfGeneration(options_.profile_path, extension_id, attempt.generation);
    if (now.present && IsInstalledByEngine(extension_id) && UnderStaging(now.path, id)) UninstallGuarded(extension_id);
    Finish();
    return;
  }
  registered_[id] = attempt;
  failed_loads_.erase(id);
  load_problems_.erase(id);
  // Read back once more, now that Chromium has read the folder: a copy that was changed in between is not left running.
  loading_[id] = attempt;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](std::string root, std::string mod, std::string hash, config::StagedCopySpec spec) { return config::VerifyStagedMod(root, mod, hash, spec); }, Root().AsUTF8Unsafe(), id,
                     attempt.hash, attempt.spec),
      base::BindOnce(&ModsEngine::OnChecked, weak_factory_.GetWeakPtr(), id, extension_id, attempt.id));
}

void ModsEngine::OnChecked(const std::string& id, const std::string& extension_id, uint64_t attempt_id, const std::string& problem) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::optional<Attempt> taken = TakeAttempt(id, attempt_id);
  if (!taken.has_value()) return;
  const Attempt& attempt = *taken;
  if (!IsCurrent(id, attempt)) {
    DiscardAttempt(id, extension_id, attempt, /*registered_by_it=*/true);
    Finish();
    return;
  }
  if (!problem.empty()) {
    // The copy that Chromium read is not what was approved: it is removed, the mod is turned off, and the person is told why until they turn it on again.
    tampered_[id] = problem;
    registered_.erase(id);
    UninstallGuarded(extension_id);
    const std::optional<config::ModRecord> record = RecordOf(id);
    if (record.has_value() && record->on) {
      config::ModRecord off = *record;
      off.on = false;
      StoreRecord(id, true, off);
    }
    Reconcile(/*may_sweep=*/false);
    if (changed_) changed_.Run();
    Rescan();
    return;
  }
  NoteRefusal(id, extension_id, attempt);
  Finish();
}

// ---- Turning on and off ----

void ModsEngine::TurnOn(const std::string& mod_id, const std::string& shown_hash, TurnOnDone done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // The request is numbered: it is carried out after a scan that starts now, and anything asked of this mod after it is the latest word.
  const uint64_t revision = ++request_[mod_id];
  RescanThen(base::BindOnce(&ModsEngine::FinishTurnOn, weak_factory_.GetWeakPtr(), mod_id, shown_hash, revision, std::move(done)));
}

void ModsEngine::FinishTurnOn(const std::string& mod_id, const std::string& shown_hash, uint64_t revision, TurnOnDone done) {
  if (IsHeld(mod_id)) {
    std::move(done).Run(false, "A copy of this mod is being approved, so it cannot be turned on until that is done.");
    return;
  }
  if (request_[mod_id] != revision) {
    // The person turned the mod off (or asked again) while this was waiting for the scan: the later request is the one that counts.
    std::move(done).Run(false, "This mod was turned off, or asked for again, before it could be turned on.");
    return;
  }
  if (!have_scan_ || !scan_problem_.empty()) {
    std::move(done).Run(false, "Crescent could not read the mods folder just now.");
    return;
  }
  config::ModEnvironment environment;
  environment.regular_profile = options_.regular_profile;
  environment.safe_mode = options_.safe_mode;
  const std::optional<config::ModRecord> before = RecordOf(mod_id);
  const config::TurnOnDecision decision = config::DecideTurnOn(before.has_value() ? &*before : nullptr, ReadOf(mod_id, Scanned(mod_id)), shown_hash, environment);
  if (!decision.ok) {
    std::move(done).Run(false, decision.refusal);
    return;
  }
  // An id that Chromium knows in any way and this Profile did not install is somebody else's: the mod is not turned on over it.
  const std::string extension_id = config::ModExtensionId(mod_id);
  if (host_->Find(extension_id).known && !IsInstalledByEngine(extension_id)) {
    std::move(done).Run(false, "Another extension already has this mod's id, so it cannot be turned on.");
    return;
  }
  StoreRecord(mod_id, true, decision.record);
  failed_loads_.erase(mod_id);
  verify_failures_.erase(mod_id);
  load_problems_.erase(mod_id);
  refused_.erase(mod_id);
  tampered_.erase(mod_id);
  Reconcile(/*may_sweep=*/false);
  std::move(done).Run(true, std::string());
  if (changed_) changed_.Run();
}

void ModsEngine::TurnOff(const std::string& mod_id, base::OnceClosure done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ++request_[mod_id];  // a turn-on that is waiting for its scan is not the latest word any more
  const std::optional<config::ModRecord> before = RecordOf(mod_id);
  if (before.has_value()) StoreRecord(mod_id, true, config::DecideTurnOff(&*before));
  if (have_scan_) Reconcile(/*may_sweep=*/false);
  if (done) std::move(done).Run();
  if (changed_) changed_.Run();
}

void ModsEngine::UnloadAll() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  for (const auto [id, record] : prefs_->GetDict(kModsPref)) {
    (void)record;
    const std::string extension_id = config::ModExtensionId(id);
      Bump(id);
    const ModsHost::Installed installed = host_->Find(extension_id);
    if (installed.present && installed.enabled && UnderStaging(installed.path, id)) DisableGuarded(extension_id);
  }
}

// ---- What happens outside ----

void ModsEngine::OnExtensionEvent(config::OutsideEvent event, const std::string& extension_id, const base::FilePath& path) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (guarded_.contains(extension_id)) return;
  // An extension that this Profile did not install is somebody else's, whatever its id: it is none of the engine's business.
  const std::string mod_id = OwnedModOf(extension_id);
  if (mod_id.empty()) return;
  const std::optional<config::ModRecord> record = RecordOf(mod_id);
  const bool from_approved_copy = record.has_value() && !record->approved.empty() && !path.empty() && path == StagedPathOf(mod_id, record->approved);
  const config::OutsideDecision decision = config::DecideOutside(record.has_value() ? &*record : nullptr, event, from_approved_copy, options_.safe_mode || !options_.regular_profile);
  if (decision.record_off && record.has_value()) {
    config::ModRecord off = *record;
    off.on = false;
    StoreRecord(mod_id, true, off);
  }
  if (event == config::OutsideEvent::kUninstalled) {
    // Removed by anyone (the extensions page, a policy, Chromium itself): the claim to the id, the registration and the live record go with it. What is registered at this id from
    // now on is not ours until the engine installs it again.
    ForgetInstalled(extension_id);
    registered_.erase(mod_id);
    RevokeStagedMod(options_.profile_path, extension_id);
  }
  if (decision.disable_again) DisableGuarded(extension_id);
  if (decision.record_off || decision.disable_again || event == config::OutsideEvent::kUninstalled) {
    if (have_scan_) Reconcile(/*may_sweep=*/false);
    if (changed_) changed_.Run();
  }
  if (decision.verify) VerifyApproved(mod_id);
}

void ModsEngine::VerifyApproved(const std::string& mod_id) {
  const std::optional<config::ModRecord> record = RecordOf(mod_id);
  const config::ScannedMod* scanned = Scanned(mod_id);
  if (!record.has_value() || !scanned || scanned->hash != record->approved || verifying_.contains(mod_id)) {
    // What runs is not what the last read says is approved: look again, and the decisions follow.
    Rescan();
    return;
  }
  verifying_.insert(mod_id);
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](std::string root, std::string id, std::string hash, config::StagedCopySpec spec) { return config::VerifyStagedMod(root, id, hash, spec); },
                     Root().AsUTF8Unsafe(), mod_id, record->approved, scanned->spec),
      base::BindOnce(&ModsEngine::OnVerified, weak_factory_.GetWeakPtr(), mod_id, record->approved));
}

void ModsEngine::OnVerified(const std::string& mod_id, const std::string& approved, const std::string& problem) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  verifying_.erase(mod_id);
  if (problem.empty()) return;
  // The copy that runs is not what was read: it is turned off, and read and made again from the folder.
  const std::optional<config::ModRecord> record = RecordOf(mod_id);
  if (record.has_value() && record->approved == approved && record->on) {
    config::ModRecord off = *record;
    off.on = false;
    StoreRecord(mod_id, true, off);
  }
  tampered_[mod_id] = problem;
  DisableGuarded(config::ModExtensionId(mod_id));
  if (have_scan_) Reconcile(/*may_sweep=*/false);
  if (changed_) changed_.Run();
  Rescan();
}

// ---- What Settings shows ----

std::vector<ModStatus> ModsEngine::Statuses() const {
  std::vector<ModStatus> out;
  out.reserve(statuses_.size());
  for (const auto& entry : statuses_) out.push_back(entry.second);
  return out;
}

const ModStatus* ModsEngine::StatusOf(const std::string& mod_id) const {
  const auto found = statuses_.find(mod_id);
  return found == statuses_.end() ? nullptr : &found->second;
}

}  // namespace crescent
