// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/file_settings.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"

namespace crescent {

namespace {

base::Value ToBaseValue(const config::PrefValue& value) {
  switch (value.kind) {
    case config::PrefValue::Kind::kBool:
      return base::Value(value.boolean);
    case config::PrefValue::Kind::kInteger:
      return base::Value(static_cast<int>(value.integer));
    case config::PrefValue::Kind::kString:
      return base::Value(value.string);
  }
  return base::Value();
}

// Why Crescent can't change the user's settings.toml right now, or empty when it can. `permanent` is for a refusal that will not go away by itself (a link, a
// read-only file): the upgrade does not try again after it. A mistake in the file, a file that can't be read now or is too large may be fixed, so it does.
struct WriteBlock {
  std::string reason;
  bool permanent = false;
};
WriteBlock CannotWrite(const ConfigService* service) {
  if (!service) return {"config files aren't available in this window", false};
  if (service->safe_mode_on()) return {"Crescent is in safe mode, so it does not read or write your config folder", true};
  if (service->config_folder().empty()) return {"there is no config folder on this computer", false};
  const config::FileStatus* status = service->status(config::kSettingsFileName);
  if (!status) return {"Crescent is still reading it", false};
  if (status->symlink) return {"it's a link to another file", true};
  if (status->read_only) return {"it's read-only", true};
  switch (status->state) {
    case config::FileState::kError:
      return {"it has a mistake on line " + std::to_string(status->error.line), false};
    case config::FileState::kUnreadable:
      return {"Crescent can't read it right now", false};
    case config::FileState::kTooLarge:
      return {"it's larger than 1 MiB", false};
    case config::FileState::kOk:
    case config::FileState::kMissing:
    case config::FileState::kSymlink:
      break;
  }
  return {};
}
std::string CannotWriteReason(const ConfigService* service) { return CannotWrite(service).reason; }

// A setting that policy, a custodian or an extension controls: Crescent does not change it, and the file's line does not make its control writable.
bool ControlledByOthers(const PrefService::Preference* preference) {
  return preference && (preference->IsManaged() || preference->IsManagedByCustodian() || preference->IsExtensionControlled());
}

}  // namespace

// One Profile's copy of the layer. It answers for the file's values first and for the command line's after, and forwards what the command line's store says.
class FileSettingsPrefStore : public PrefStore, public PrefStore::Observer {
 public:
  FileSettingsPrefStore(scoped_refptr<PrefStore> command_line, config::SettingScope scope, const std::map<std::string, base::Value, std::less<>>& initial)
      : scope_(scope), command_line_(std::move(command_line)) {
    for (const auto& [key, value] : initial) values_.emplace(key, value.Clone());
    if (command_line_) command_line_->AddObserver(this);
    FileSettings::Get().stores_.push_back(this);
  }

  config::SettingScope scope() const { return scope_; }

  // PrefStore
  void AddObserver(PrefStore::Observer* observer) override { observers_.AddObserver(observer); }
  void RemoveObserver(PrefStore::Observer* observer) override { observers_.RemoveObserver(observer); }
  bool HasObservers() const override { return !observers_.empty(); }
  bool IsInitializationComplete() const override { return !command_line_ || command_line_->IsInitializationComplete(); }
  bool GetValue(std::string_view key, const base::Value** result) const override {
    auto it = values_.find(key);
    if (it != values_.end()) {
      if (result) *result = &it->second;
      return true;
    }
    return command_line_ && command_line_->GetValue(key, result);
  }
  base::DictValue GetValues() const override {
    base::DictValue all = command_line_ ? command_line_->GetValues() : base::DictValue();
    for (const auto& [key, value] : values_) all.SetByDottedPath(key, value.Clone());
    return all;
  }

  // PrefStore::Observer: the command-line store's own changes pass through.
  void OnPrefValueChanged(std::string_view key) override {
    observers_.Notify(&PrefStore::Observer::OnPrefValueChanged, key);
  }
  void OnInitializationCompleted(bool succeeded) override {
    observers_.Notify(&PrefStore::Observer::OnInitializationCompleted, succeeded);
  }

  // Makes the file's values exactly `next`, then tells the observers about every key that appeared, changed or went away (after all of them are in place, so an
  // observer that reads another covered preference sees the whole new state).
  void Apply(const std::map<std::string, base::Value, std::less<>>& next) {
    std::vector<std::string> changed;
    for (auto it = values_.begin(); it != values_.end();) {
      if (next.find(it->first) == next.end()) {
        changed.push_back(it->first);
        it = values_.erase(it);
      } else {
        ++it;
      }
    }
    for (const auto& [key, value] : next) {
      auto it = values_.find(key);
      if (it == values_.end()) {
        values_.emplace(key, value.Clone());
        changed.push_back(key);
      } else if (it->second != value) {
        it->second = value.Clone();
        changed.push_back(key);
      }
    }
    for (const std::string& key : changed) observers_.Notify(&PrefStore::Observer::OnPrefValueChanged, std::string_view(key));
  }

 private:
  ~FileSettingsPrefStore() override {
    if (command_line_) command_line_->RemoveObserver(this);
    auto& stores = FileSettings::Get().stores_;
    std::erase(stores, this);
  }

  const config::SettingScope scope_;
  scoped_refptr<PrefStore> command_line_;
  std::map<std::string, base::Value, std::less<>> values_;
  base::ObserverList<PrefStore::Observer, true> observers_;
};

// static
FileSettings& FileSettings::Get() {
  static base::NoDestructor<FileSettings> instance;
  return *instance;
}

FileSettings::FileSettings() = default;
FileSettings::~FileSettings() = default;

void FileSettings::Attach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_ == service) return;
  if (service_) service_->RemoveObserver(this);
  service_ = service;
  if (!service_) return;
  service_->AddObserver(this);
  // A service that has already read the file has told nobody who was not there yet.
  if (const config::Value* merged = service_->merged(config::kSettingsFileName)) Apply(*merged);
  if (service_->loaded()) OnModeChanged();
}

void FileSettings::PreloadMode(const std::optional<config::Mode>& mode) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ApplyMode(mode.has_value() ? &*mode : nullptr);
}

void FileSettings::OnModeChanged() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) ApplyMode(service_->active_mode());
}

void FileSettings::ApplyMode(const config::Mode* mode) {
  std::map<std::string, base::Value, std::less<>> next;
  if (mode) {
    for (const config::ResolvedSetting& setting : mode->settings) next.emplace(setting.spec->pref, ToBaseValue(setting.value));
  }
  mode_title_ = mode ? mode->title : std::string();
  if (next == mode_values_) return;
  mode_values_ = std::move(next);
  PushToStores();
}

void FileSettings::Preload(const config::Value& merged) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Apply(merged);
}

void FileSettings::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // The browser's Local State is going away with the browser (also when no service was ever attached); an upgrade that has not started will not.
  local_state_ = nullptr;
  moved_.clear();
  if (!service_ || service_ != service) return;
  service_->RemoveObserver(this);
  service_ = nullptr;
  upgrade_pending_ = false;
  upgrade_done_.Reset();
}

void FileSettings::SetSafeModeDefaults(bool on) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (safe_mode_defaults_ == on) return;
  safe_mode_defaults_ = on;
  PushToStores();
}

void FileSettings::ResetForTesting() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) service_->RemoveObserver(this);
  service_ = nullptr;
  local_state_ = nullptr;
  safe_mode_defaults_ = false;
  upgrade_pending_ = false;
  upgrade_done_.Reset();
  moved_.clear();
  values_.clear();
  mode_values_.clear();
  mode_title_.clear();
  warnings_.clear();
  PushToStores();
}

void FileSettings::OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (file != config::kSettingsFileName) return;
  Apply(merged);
  MaybeRunUpgrade();
}

void FileSettings::Apply(const config::Value& merged) {
  config::SettingsResolved resolved = config::ResolveSettings(merged);
  std::map<std::string, base::Value, std::less<>> next;
  for (const config::ResolvedSetting& setting : resolved.settings) next.emplace(setting.spec->pref, ToBaseValue(setting.value));
  warnings_ = std::move(resolved.warnings);
  if (next == values_) {
    ClearMoved();
    return;
  }
  values_ = std::move(next);
  PushToStores();
  ClearMoved();
}

void FileSettings::PushToStores() {
  // A copy of the list: an observer may open a Profile, which makes a store.
  const std::vector<raw_ptr<FileSettingsPrefStore>> stores = stores_;
  for (FileSettingsPrefStore* store : stores) {
    if (std::ranges::find(stores_, store) != stores_.end()) store->Apply(ValuesOfScope(store->scope()));
  }
}

std::map<std::string, base::Value, std::less<>> FileSettings::ValuesOfScope(config::SettingScope scope) const {
  std::map<std::string, base::Value, std::less<>> out;
  for (const auto& [pref, value] : values_) {
    const config::SettingSpec* spec = config::FindSettingByPref(pref);
    if (spec && spec->scope == scope) out.emplace(pref, value.Clone());
  }
  // Safe mode: no file, so Local State's stored values must not show through. The registered default is held above them for this run (SetSafeModeDefaults).
  if (safe_mode_defaults_ && scope == config::SettingScope::kLocalState && local_state_) {
    for (const config::SettingSpec* spec : config::SettingsOfScope(scope)) {
      if (out.find(spec->pref) != out.end() || !local_state_->FindPreference(spec->pref)) continue;
      if (const base::Value* fallback = local_state_->GetDefaultPrefValue(spec->pref)) out.emplace(spec->pref, fallback->Clone());
    }
  }
  for (const auto& [pref, value] : mode_values_) {
    const config::SettingSpec* spec = config::FindSettingByPref(pref);
    if (spec && spec->scope == scope) out.insert_or_assign(pref, value.Clone());
  }
  return out;
}

scoped_refptr<PrefStore> FileSettings::WrapCommandLineStore(scoped_refptr<PrefStore> command_line) {
  return Wrap(std::move(command_line), config::SettingScope::kProfile);
}

scoped_refptr<PrefStore> FileSettings::WrapLocalStateCommandLineStore(scoped_refptr<PrefStore> command_line, PrefService* local_state) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  local_state_ = local_state;
  return Wrap(std::move(command_line), config::SettingScope::kLocalState);
}

// ---- The one-time upgrade ----

namespace {

// What the thread pool answers first: has the upgrade been done (the marker, in the user data directory or in the config folder), and is the config folder itself a link.
UpgradeMarkerState ReadUpgradeMarkers(const base::FilePath& data_dir, const base::FilePath& config_dir) {
  UpgradeMarkerState state;
  state.done = base::PathExists(data_dir.AppendASCII(kSettingsUpgradeMarkerName)) ||
               (!config_dir.empty() && base::PathExists(config_dir.AppendASCII(kSettingsUpgradeMarkerName)));
  state.folder_linked = !config_dir.empty() && base::IsLink(config_dir);
  return state;
}

// Before the first key is moved: the keys and their old values (kUpgradeMovedName, keeping what an earlier try wrote), and a copy of the person's settings.toml (an
// older copy is kept). Empty when both are on disk, else why not.
std::string WriteUpgradeBackups(const base::FilePath& data_dir, const base::FilePath& config_dir, base::DictValue moved) {
  const base::FilePath moved_file = data_dir.AppendASCII(kUpgradeMovedName);
  base::DictValue all;
  std::string earlier_text;
  if (base::ReadFileToString(moved_file, &earlier_text)) {
    if (std::optional<base::DictValue> earlier = base::JSONReader::ReadDict(earlier_text, base::JSON_PARSE_RFC)) all = std::move(*earlier);
  }
  for (auto [key, value] : moved) {
    if (!all.Find(key)) all.Set(key, std::move(value));
  }
  std::string json;
  if (!base::JSONWriter::WriteWithOptions(all, base::JSONWriter::OPTIONS_PRETTY_PRINT, &json) || !base::WriteFile(moved_file, json))
    return "the old values could not be saved in the user data folder";
  const base::FilePath user_file = config_dir.AppendASCII(config::kSettingsFileName);
  const base::FilePath copy = config_dir.AppendASCII(kSettingsBeforeUpgradeName);
  if (base::PathExists(user_file) && !base::PathExists(copy) && !base::CopyFile(user_file, copy)) return "settings.toml could not be copied first";
  return std::string();
}

bool WriteUpgradeMarkers(const base::FilePath& data_dir, const base::FilePath& config_dir) {
  constexpr char kText[] = "Crescent moved the browser-wide settings you had changed into settings.toml once. This file stops it from doing that again.\n";
  const bool ok = base::WriteFile(data_dir.AppendASCII(kSettingsUpgradeMarkerName), kText);
  // Also in the config folder, when it is there and is not a link: a second data directory that shares the folder then adds no key.
  if (!config_dir.empty() && base::DirectoryExists(config_dir) && !base::IsLink(config_dir))
    base::WriteFile(config_dir.AppendASCII(kSettingsUpgradeMarkerName), kText);
  return ok;
}

const char* OutcomeName(FileSettings::UpgradeResult::Outcome outcome) {
  switch (outcome) {
    case FileSettings::UpgradeResult::Outcome::kAlreadyDone: return "already done";
    case FileSettings::UpgradeResult::Outcome::kNothingToWrite: return "nothing to move";
    case FileSettings::UpgradeResult::Outcome::kWritten: return "moved";
    case FileSettings::UpgradeResult::Outcome::kSkipped: return "skipped";
    case FileSettings::UpgradeResult::Outcome::kFailed: return "failed";
  }
  return "";
}

}  // namespace

std::vector<FileSettings::UpgradeKey> FileSettings::LocalStateChanges() const {
  std::vector<UpgradeKey> keys;
  if (!local_state_) return keys;
  for (const config::SettingSpec* spec : config::SettingsOfScope(config::SettingScope::kLocalState)) {
    if (values_.find(spec->pref) != values_.end()) continue;  // the person's file already says
    const base::Value* user = local_state_->GetUserPrefValue(spec->pref);
    const base::Value* fallback = local_state_->GetDefaultPrefValue(spec->pref);
    if (!user || !fallback || *user == *fallback) continue;  // never changed (or changed back): it keeps following Crescent's defaults
    std::optional<config::PrefValue> value;
    if (user->is_bool()) value = config::PrefValue::Bool(user->GetBool());
    else if (user->is_int()) value = config::PrefValue::Integer(user->GetInt());
    else if (user->is_string()) value = config::PrefValue::String(user->GetString());
    if (value && config::PrefToFile(*spec, *value)) keys.push_back({spec, std::move(*value), user->Clone()});
  }
  return keys;
}

// A key an earlier try moved into the file but did not get to clear (a quit in between): the file holds the same value now, so the Local State copy is only a
// hidden duplicate that would come back when the line is taken out. Cleared (a different value in the file is the person's own choice and stays untouched).
void FileSettings::ClearLeftovers() {
  if (!local_state_) return;
  for (const config::SettingSpec* spec : config::SettingsOfScope(config::SettingScope::kLocalState)) {
    auto it = values_.find(spec->pref);
    const base::Value* user = local_state_->GetUserPrefValue(spec->pref);
    if (it != values_.end() && user && *user == it->second) local_state_->ClearPref(spec->pref);
  }
}

void FileSettings::ClearMoved() {
  if (!local_state_) {
    moved_.clear();
    return;
  }
  // A key leaves Local State only once the file's value is the one in force (the layer holds it): clearing earlier would show the default for a moment.
  std::erase_if(moved_, [this](const std::string& pref) {
    if (values_.find(pref) == values_.end()) return false;
    local_state_->ClearPref(pref);
    return true;
  });
}

void FileSettings::CheckLocalStateLayer() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (local_state_) return;
  if (ValuesOfScope(config::SettingScope::kLocalState).empty()) return;
  LOG(ERROR) << "Crescent config: settings.toml sets a browser-wide setting, but Local State has no settings layer (the hunk in ChromeFeatureListCreator is missing); "
                "the setting does not apply";
}

void FileSettings::StartLocalStateUpgrade(const base::FilePath& user_data_dir, UpgradeCallback done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!local_state_ || user_data_dir.empty()) {
    LOG(ERROR) << "Crescent config: the settings.toml upgrade has no Local State to look at";
    if (done) {
      UpgradeResult result;
      result.outcome = UpgradeResult::Outcome::kSkipped;
      result.message = "there is no Local State to look at";
      std::move(done).Run(std::move(result));
    }
    return;
  }
  upgrade_dir_ = user_data_dir;
  upgrade_done_ = std::move(done);
  upgrade_pending_ = true;
  MaybeRunUpgrade();
}

void FileSettings::MaybeRunUpgrade() {
  // The upgrade waits for the service's first look at settings.toml: it needs to know whether the file can be changed.
  if (!upgrade_pending_ || !service_ || !service_->status(config::kSettingsFileName)) return;
  upgrade_pending_ = false;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&FileSettings::RunUpgrade, weak_factory_.GetWeakPtr()));
}

void FileSettings::RunUpgrade() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  UpgradeCallback done = std::move(upgrade_done_);
  const base::FilePath data_dir = upgrade_dir_;
  const base::FilePath config_dir = service_ ? service_->config_folder() : base::FilePath();
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&ReadUpgradeMarkers, data_dir, config_dir),
      base::BindOnce(&FileSettings::OnUpgradeMarkers, weak_factory_.GetWeakPtr(), std::move(done)));
}

void FileSettings::OnUpgradeMarkers(UpgradeCallback done, UpgradeMarkerState markers) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  UpgradeResult result;
  if (markers.done) {
    result.outcome = UpgradeResult::Outcome::kAlreadyDone;
    FinishUpgrade(std::move(result), /*set_marker=*/false, std::move(done));
    return;
  }
  ClearLeftovers();
  std::vector<UpgradeKey> keys = LocalStateChanges();
  if (keys.empty()) {
    result.outcome = UpgradeResult::Outcome::kNothingToWrite;
    FinishUpgrade(std::move(result), /*set_marker=*/true, std::move(done));
    return;
  }
  const WriteBlock block = CannotWrite(service_);
  if (markers.folder_linked || !block.reason.empty()) {
    result.outcome = UpgradeResult::Outcome::kSkipped;
    result.message = markers.folder_linked ? "the config folder is a link (a dotfile manager's), so nothing is written into it"
                                           : "settings.toml can't be changed: " + block.reason;
    // A link or a read-only file stays so: asking again at every launch would change nothing. A file with a mistake in it may be fixed: the next launch tries again.
    FinishUpgrade(std::move(result), /*set_marker=*/markers.folder_linked || block.permanent, std::move(done));
    return;
  }
  const base::FilePath data_dir = upgrade_dir_;
  const base::FilePath config_dir = service_->config_folder();
  base::DictValue moved;
  for (const UpgradeKey& key : keys) moved.Set(key.spec->pref, key.old_value.Clone());
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&WriteUpgradeBackups, data_dir, config_dir, std::move(moved)),
      base::BindOnce(&FileSettings::OnUpgradeBackups, weak_factory_.GetWeakPtr(), std::move(keys), std::move(done)));
}

void FileSettings::OnUpgradeBackups(std::vector<UpgradeKey> keys, UpgradeCallback done, std::string error) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!error.empty()) {
    UpgradeResult result;
    result.outcome = UpgradeResult::Outcome::kSkipped;
    result.message = error;
    FinishUpgrade(std::move(result), /*set_marker=*/false, std::move(done));
    return;
  }
  WriteUpgradeKeys(std::move(keys), 0, UpgradeResult(), std::move(done));
}

void FileSettings::WriteUpgradeKeys(std::vector<UpgradeKey> keys, size_t index, UpgradeResult result, UpgradeCallback done) {
  if (index == keys.size()) {
    result.outcome = UpgradeResult::Outcome::kWritten;
    FinishUpgrade(std::move(result), /*set_marker=*/true, std::move(done));
    return;
  }
  const config::SettingSpec* spec = keys[index].spec.get();
  // The same write as Settings makes (comments kept, a backup of the file first, an editor's save in the middle is tried once more).
  // The value is taken out first: a call's arguments are made in any order (last to first on Windows), and one of them takes the keys away.
  config::PrefValue value = keys[index].value;
  WriteOnce(ProfilePrefsGetter(), spec->pref, std::move(value), /*retried=*/false, ConfigWriter::kUpdate,
        base::BindOnce(
            [](base::WeakPtr<FileSettings> self, std::vector<UpgradeKey> keys, size_t index, UpgradeResult result, UpgradeCallback done, std::u16string error) {
              if (!self) return;
              if (!error.empty()) {
                // The keys before this one are in the file, and are cleared from Local State as soon as the file's reload holds them. No marker: the next launch moves the rest.
                result.outcome = UpgradeResult::Outcome::kFailed;
                result.message = base::UTF16ToUTF8(error);
                self->FinishUpgrade(std::move(result), /*set_marker=*/false, std::move(done));
                return;
              }
              result.written.push_back(config::SettingPath(*keys[index].spec));
              self->moved_.push_back(keys[index].spec->pref);
              self->ClearMoved();  // when the reload already holds it; else Apply does it
              self->WriteUpgradeKeys(std::move(keys), index + 1, std::move(result), std::move(done));
            },
            weak_factory_.GetWeakPtr(), std::move(keys), index, std::move(result), std::move(done)));
}

void FileSettings::FinishUpgrade(UpgradeResult result, bool set_marker, UpgradeCallback done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto report = [](UpgradeResult result, UpgradeCallback done) {
    // The one line in the log about the upgrade.
    std::string line = std::string("Crescent config: settings.toml upgrade ") + OutcomeName(result.outcome);
    if (!result.written.empty()) line += " (" + std::to_string(result.written.size()) + " moved)";
    if (!result.message.empty()) line += ": " + result.message;
    line += result.marker_written ? "; done for good" : (result.outcome == UpgradeResult::Outcome::kAlreadyDone ? std::string() : "; will try again at the next launch");
    if (result.outcome == UpgradeResult::Outcome::kSkipped || result.outcome == UpgradeResult::Outcome::kFailed) LOG(WARNING) << line;
    else LOG(INFO) << line;
    if (done) std::move(done).Run(std::move(result));
  };
  if (!set_marker) {
    report(std::move(result), std::move(done));
    return;
  }
  const base::FilePath data_dir = upgrade_dir_;
  const base::FilePath config_dir = service_ ? service_->config_folder() : base::FilePath();
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&WriteUpgradeMarkers, data_dir, config_dir),
      base::BindOnce(
          [](decltype(report) report, UpgradeResult result, UpgradeCallback done, bool ok) {
            result.marker_written = ok;
            if (!ok && result.message.empty()) result.message = "the marker could not be written in the user data folder";
            report(std::move(result), std::move(done));
          },
          report, std::move(result), std::move(done)));
}

scoped_refptr<PrefStore> FileSettings::Wrap(scoped_refptr<PrefStore> command_line, config::SettingScope scope) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return base::MakeRefCounted<FileSettingsPrefStore>(std::move(command_line), scope, ValuesOfScope(scope));
}

// static
std::u16string FileSettings::UnknownPrivateEngineNote(std::string_view keyword, bool* logged) {
  static base::NoDestructor<std::set<std::string, std::less<>>> already;
  const bool first = already->insert(std::string(keyword)).second;
  if (first) LOG(WARNING) << "Crescent settings: settings.toml's [search] private_engine names \"" << keyword << "\", which is not a search engine in this Profile";
  if (logged) *logged = first;
  return u"settings.toml names \"" + base::UTF8ToUTF16(keyword) + u"\", which isn't a search engine in this Profile";
}

FileSettings::RowState FileSettings::Row(std::string_view pref, const PrefService* prefs) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  RowState row;
  const config::SettingSpec* spec = config::FindSettingByPref(pref);
  if (!spec) return row;
  // Policy, a custodian or an extension decides this setting: the file's line is not what the control would change, and it stays locked as it is without a file.
  if (prefs && ControlledByOthers(prefs->FindPreference(pref))) return row;
  if (ModeSets(pref)) {
    row.file_controlled = true;  // a change would not show: the control is off until the mode is
    row.note = u"Set by the mode " + base::UTF8ToUTF16(mode_title_);
    return row;
  }
  row.in_file = Sets(pref);
  const bool browser_wide = spec->scope == config::SettingScope::kLocalState;
  // A browser-wide setting lives in the file and nowhere else, so every change of it goes there, the first one creating the file.
  row.file_controlled = row.in_file || browser_wide;
  if (!row.file_controlled) return row;
  const std::string reason = CannotWriteReason(service_);
  row.writable = reason.empty();
  if (row.in_file) {
    row.note = row.writable ? (browser_wide ? u"Set in settings.toml for the whole browser" : u"Set in settings.toml for every Profile")
                            : u"Set in settings.toml, which Crescent can't change: " + base::UTF8ToUTF16(reason);
  } else if (!row.writable) {
    row.note = u"This setting is kept in settings.toml, which Crescent can't change: " + base::UTF8ToUTF16(reason);
  }
  return row;
}

void FileSettings::Write(std::string_view pref, config::PrefValue value, base::OnceCallback<void(std::u16string)> done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  WriteOnce(ProfilePrefsGetter(), pref, std::move(value), /*retried=*/false, ConfigWriter::kSettings, std::move(done));
}

void FileSettings::Change(PrefService* profile_prefs, std::string_view pref, config::PrefValue value, base::OnceCallback<void(std::u16string)> done) {
  Change(base::BindRepeating([](PrefService* prefs) { return prefs; }, base::Unretained(profile_prefs)), pref, std::move(value), std::move(done));
}

void FileSettings::Change(ProfilePrefsGetter profile_prefs, std::string_view pref, config::PrefValue value, base::OnceCallback<void(std::u16string)> done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ChangeOnce(std::move(profile_prefs), pref, std::move(value), /*retried=*/false, std::move(done));
}

void FileSettings::ChangeOnce(ProfilePrefsGetter profile_prefs, std::string_view pref, config::PrefValue value, bool retried, base::OnceCallback<void(std::u16string)> done) {
  PrefService* prefs = profile_prefs ? profile_prefs.Run() : nullptr;
  const PrefService::Preference* preference = prefs ? prefs->FindPreference(pref) : nullptr;
  if (ControlledByOthers(preference)) {
    std::move(done).Run(u"This setting can't be changed here.");
    return;
  }
  // Nothing is written: what is shown is the mode's, and the person's own value is what comes back when it is off.
  if (ModeSets(pref)) {
    std::move(done).Run(u"Set by the mode " + base::UTF8ToUTF16(mode_title_));
    return;
  }
  const config::SettingSpec* spec = config::FindSettingByPref(pref);
  if (Sets(pref) || (spec && spec->scope == config::SettingScope::kLocalState)) {
    WriteOnce(std::move(profile_prefs), pref, std::move(value), retried, ConfigWriter::kSettings, std::move(done));
    return;
  }
  if (!preference || !preference->IsUserModifiable()) {
    std::move(done).Run(u"This setting can't be changed here.");
    return;
  }
  const std::string name(pref);
  switch (value.kind) {
    case config::PrefValue::Kind::kBool:
      if (preference->GetType() == base::Value::Type::BOOLEAN) prefs->SetBoolean(name, value.boolean);
      break;
    case config::PrefValue::Kind::kInteger:
      if (preference->GetType() == base::Value::Type::INTEGER) prefs->SetInteger(name, static_cast<int>(value.integer));
      break;
    case config::PrefValue::Kind::kString:
      if (preference->GetType() == base::Value::Type::STRING) prefs->SetString(name, value.string);
      break;
  }
  std::move(done).Run(std::u16string());
}

void FileSettings::WriteOnce(ProfilePrefsGetter profile_prefs, std::string_view pref, config::PrefValue value, bool retried, ConfigWriter writer,
                             base::OnceCallback<void(std::u16string)> done) {
  const config::SettingSpec* spec = config::FindSettingByPref(pref);
  std::optional<config::Value> file_value = spec ? config::PrefToFile(*spec, value) : std::nullopt;
  if (!spec || !file_value) {
    std::move(done).Run(u"That value can't be written to settings.toml.");
    return;
  }
  const std::string reason = CannotWriteReason(service_);
  if (!reason.empty()) {
    std::move(done).Run(u"settings.toml can't be changed: " + base::UTF8ToUTF16(reason));
    return;
  }
  service_->WriteValue(
      config::kSettingsFileName, {spec->section, spec->key}, std::move(*file_value),
      base::BindOnce(
          [](base::WeakPtr<FileSettings> self, ProfilePrefsGetter profile_prefs, std::string pref, config::PrefValue value, bool retried, ConfigWriter writer,
             base::OnceCallback<void(std::u16string)> done, ConfigWriteResult result) {
            if (result.ok()) {
              std::move(done).Run(std::u16string());
              return;
            }
            // An editor saved the file while this write was prepared: nothing was written, and trying again is safe. Once. The editor may have taken the key out
            // (the service has read the file again by now): the change is then for the Profile, as a new one would be, not the key written back into the file.
            if (result.status == config::WriteStatus::kFileChanged && !retried && self && self->service_) {
              if (profile_prefs) {
                self->ChangeOnce(std::move(profile_prefs), pref, std::move(value), /*retried=*/true, std::move(done));
              } else {
                self->WriteOnce(ProfilePrefsGetter(), pref, std::move(value), /*retried=*/true, writer, std::move(done));
              }
              return;
            }
            std::move(done).Run(base::UTF8ToUTF16(result.message.empty() ? std::string(config::WriteStatusMessage(result.status)) : result.message));
          },
          weak_factory_.GetWeakPtr(), std::move(profile_prefs), std::string(pref), std::move(value), retried, writer, std::move(done)),
      writer);
}

}  // namespace crescent
