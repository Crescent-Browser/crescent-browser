// Copyright 2026 Crescent Authors. MIT License.
// settings.toml as an override layer for every Profile (issue #279, PRs 3 and 4).
//
// The config folder belongs to the person, not to a Profile, but the settings it covers (appearance, sidebar, Peek, Little Crescent, search options) are stored
// per Profile (the map is in native/core/config/settings_map.h). The rule:
//   * A key set in settings.toml (the shipped default overlaid by the user's file) applies to EVERY Profile and wins over that Profile's own value.
//   * Take the key out of the file and each Profile's own value is back. Nothing is ever written to a Profile's Preferences for this: the file's values live in
//     a layer above them.
//   * A key the file does not set behaves exactly as before: it is the Profile's own, Settings writes the Profile's preference, and no file is created.
//
// The layer is a PrefStore in the slot of Chromium's command-line store (the one layer between the extensions' and the user's). It holds the values the file
// sets, keeps the command-line store's own values too, and tells every pref observer of every Profile when a file value appears, changes or goes away, so open
// windows follow an edit of the file live. Choosing that slot, rather than the managed (policy) one, matters: nothing in Chromium treats a command-line
// preference as the organisation's (no "managed by your organisation" notice, no policy reporting), while it still sits above the user's value, so
// PrefService::Preference::IsUserModifiable() is false while the file holds the key, and the code that writes a Profile's own value (WriteAppearanceMode,
// the Settings rows) leaves it alone. Policy and extensions still win over it, as they do over the command line.
//
// The browser-wide settings (the two content-blocking switches live in Local State, one value for the whole browser on this computer) follow the same rule through
// the same kind of layer, in the command-line slot of Local State's pref service (WrapLocalStateCommandLineStore): a key set in the file is the browser's value
// and wins over Local State's own. Each store only holds the keys of its own scope. Unlike a Profile's setting, a browser-wide setting has no value of its own
// to fall back on: the file is the one place it lives. A change in Settings or Welcome is written to the file (the file is created on the first change), and
// taking the line out gives Crescent's default.
//
// The one-time upgrade (issue #279, "Upgrading existing users"): the first time a browser with this code runs, each browser-wide setting the person had changed
// in Local State MOVES into settings.toml (StartLocalStateUpgrade): written there, then cleared from Local State. Per-Profile values are never copied, because
// two Profiles may differ.
//
// A mode that is on (modes/<id>.toml, ConfigService::active_mode) sets keys the same way, above the file: its values are held in the same layers, apart from the
// file's, so that turning it off gives back exactly what was there, and nothing that writes, moves or clears a value ever sees a mode's.
//
// Everything here runs on the UI thread.
#ifndef CRESCENT_FILE_SETTINGS_H_
#define CRESCENT_FILE_SETTINGS_H_

#include <map>
#include <memory>
#include <string>
#include <optional>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/observer_list.h"
#include "base/sequence_checker.h"
#include "base/values.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_store.h"
#include "crescent/config_service.h"
#include <native/core/config/settings_map.h>

namespace crescent {

class FileSettingsPrefStore;

// What the upgrade finds on disk first (file_settings.cc).
struct UpgradeMarkerState {
  bool done = false;           // a marker is there (in the user data directory, or in the config folder)
  bool folder_linked = false;  // the config folder itself is a symbolic link
};

// The files of the upgrade.
//   * kSettingsUpgradeMarkerName: the marker that makes it run once. It is made in the user data directory, and also in the config folder when that folder is
//     already there and is not a link: the folder belongs to the person, so a second data directory that shares it finds the marker and adds no key. (A folder
//     that is not there is not made for a marker, and a link's target is never written by an upgrade nobody asked for.)
//   * kUpgradeMovedName (user data directory): the keys the upgrade moved and the values Local State held for them, as a small JSON, written before the first key
//     is moved.
//   * kSettingsBeforeUpgradeName (config folder): the person's settings.toml as it was before the upgrade's first write (when there was one). The single rolling
//     ".bak" keeps only the file before the last write.
inline constexpr char kSettingsUpgradeMarkerName[] = "settings-toml-upgrade.done";
inline constexpr char kUpgradeMovedName[] = "settings-toml-upgrade-moved.json";
inline constexpr char kSettingsBeforeUpgradeName[] = "settings.toml.before-upgrade";

// Whether the upgrade may run for this process. It changes the person's real settings.toml, so it only runs for the person's real browser: when the config folder
// was named on purpose (--crescent-config-dir or CRESCENT_CONFIG_DIR: a test or a second copy with a folder of its own) or when there is no --user-data-dir switch
// (the default data directory). A run with another data directory and the default config folder never touches that folder.
inline bool LocalStateUpgradeAllowed(bool config_folder_named, bool has_user_data_dir_switch) { return config_folder_named || !has_user_data_dir_switch; }

class FileSettings : public ConfigObserver {
 public:
  static FileSettings& Get();
  FileSettings(const FileSettings&) = delete;
  FileSettings& operator=(const FileSettings&) = delete;

  // Follows `service`'s settings.toml from now on (its current value is taken at once when it has been loaded). The browser's one service is attached by
  // ConfigService::StartBrowserService and detached by StopBrowserService; a test attaches its own.
  void Attach(ConfigService* service);
  // Startup: the settings.toml the browser read before any Profile exists (ConfigService::StartBrowserService). Profiles made after this have the file's values
  // from their first moment, and the service's own first load, which finds the same values, tells nobody.
  void Preload(const config::Value& merged);
  // Startup, after Preload: the settings of the mode that is on, when one is.
  void PreloadMode(const std::optional<config::Mode>& mode);
  // Stops following `service` (a different one stays attached). The values the file set stay in the layer: they belong to what the Profiles already show,
  // until the next attach.
  void Detach(ConfigService* service);
  // Tests only: no service, no values; the layers of Profiles that still exist are emptied (and tell their observers).
  void ResetForTesting();

  // ---- Safe mode (crescent/safe_mode.h) ----
  // Safe mode does not read settings.toml, so a browser-wide setting that Local State still holds from before the upgrade (one the upgrade has not moved into the file
  // yet) would show through as if nobody had said otherwise. While this is on, the layer above Local State holds the registered default of every browser-wide
  // setting instead, for this run only. Nothing is written to Local State or cleared from it, so the next ordinary start sees the person's own values again (and
  // the upgrade, which does not run in safe mode, still has them to move). A Profile's settings are not touched: they never depended on the file.
  // The browser calls this once, at startup, for the run it is in; the layers that exist already are updated at once.
  void SetSafeModeDefaults(bool on);

  // ---- Settings (the window) ----
  struct RowState {
    bool in_file = false;         // the file sets this preference: it is the file's value (for every Profile, or for the whole browser)
    bool file_controlled = false; // a change goes to the file, not to a preference: the file sets the key, or the key is browser-wide (its only home is the file)
    bool writable = false;        // and Crescent can change that line of the file
    std::u16string note;          // under the control when file_controlled: "Set in settings.toml for every Profile", or why the control is disabled
  };
  // `prefs` (the preferences the control reads: the Profile's, or Local State for a browser-wide setting) is looked at so that a setting that policy, a custodian or an
  // extension controls is never file_controlled: its control stays locked, as it is without a file.
  RowState Row(std::string_view pref, const PrefService* prefs = nullptr) const;
  // The sentence under "Search in private windows" when settings.toml names a keyword that is no search engine of this Profile ("duckduckgo.com" is one; "ddg" is not):
  // the searches then use the default engine. Written to the log once per keyword (`logged`, when given, says whether this call did).
  static std::u16string UnknownPrivateEngineNote(std::string_view keyword, bool* logged = nullptr);
  // Whether the file sets this preference now.
  bool Sets(std::string_view pref) const { return values_.find(pref) != values_.end(); }
  // Whether the mode that is on sets this preference. Such a setting cannot be changed until the mode is off.
  bool ModeSets(std::string_view pref) const { return mode_values_.find(pref) != mode_values_.end(); }
  // Local State, as given to WrapLocalStateCommandLineStore; null without it.
  PrefService* local_state() const { return local_state_; }
  // Changes that one key in the user's settings.toml (nothing else in the file) and tells `done` when it is on disk, or why it is not (a plain sentence).
  // The row follows the reload, not this call. A write that finds the file changed under it is tried once more before it fails (a Change decides again where the value goes,
  // by the file as it is then).
  void Write(std::string_view pref, config::PrefValue value, base::OnceCallback<void(std::u16string)> done);

  // A change made in Settings to a covered setting: a Profile setting goes to that one line of the user's file when the file sets the key, else the Profile's own
  // preference is set, exactly as before, and no file is created or touched. A browser-wide setting always goes to the file (created on the first change). A setting
  // that policy, a custodian or an extension controls is not changed. `done` hears an empty text when it worked, or a plain sentence.
  void Change(PrefService* profile_prefs, std::string_view pref, config::PrefValue value, base::OnceCallback<void(std::u16string)> done);
  // The same, for a caller whose Profile may be gone by the time the answer comes (a change tried again after an editor saved the file looks the Profile up
  // again): `profile_prefs` returns its preferences, or null.
  using ProfilePrefsGetter = base::RepeatingCallback<PrefService*()>;
  void Change(ProfilePrefsGetter profile_prefs, std::string_view pref, config::PrefValue value, base::OnceCallback<void(std::u16string)> done);

  // The values the file sets now, by preference name.
  const std::map<std::string, base::Value, std::less<>>& values() const { return values_; }
  // The values of one scope (what a store of that scope holds).
  std::map<std::string, base::Value, std::less<>> ValuesOfScope(config::SettingScope scope) const;
  // What the map found wrong with the merged file (the same lines as config-status.json's warnings for it).
  const std::vector<std::string>& warnings() const { return warnings_; }

  // ---- The layer ----
  // `command_line` is the Profile's own command-line store (kept: its values still apply). Returns the store to hand to the pref service factory in its place.
  // It holds the file's Profile-scope keys.
  scoped_refptr<PrefStore> WrapCommandLineStore(scoped_refptr<PrefStore> command_line);
  // The same for Local State's command-line store (the one ChromeFeatureListCreator swaps in after the switches are final). It holds the file's Local State keys.
  // `local_state` is the pref service that store goes into (for the upgrade below); it must outlive this layer's attachment (Detach lets go of it).
  scoped_refptr<PrefStore> WrapLocalStateCommandLineStore(scoped_refptr<PrefStore> command_line, PrefService* local_state = nullptr);

  // ---- The one-time upgrade ----
  struct UpgradeResult {
    enum class Outcome {
      kAlreadyDone,     // the marker was there: nothing was looked at
      kNothingToWrite,  // no browser-wide setting was changed from its default (a new install, or never touched), or the file already sets it: marker set
      kWritten,         // every changed one is in the file now and cleared from Local State: marker set
      kSkipped,         // not done: see `message`. A link (the file, or the config folder) or a read-only file is permanent (marker set); a broken or unreadable file is not
                        // (no marker, the next launch tries again), nor is a failed backup
      kFailed,          // a write failed half way: the ones before it stay and are cleared from Local State, no marker, the next launch moves the rest
    };
    Outcome outcome = Outcome::kNothingToWrite;
    std::vector<std::string> written;  // "section.key" of each key written
    std::string message;               // why, for kSkipped and kFailed
    bool marker_written = false;       // the marker is on disk now (so the upgrade will not run again)
  };
  using UpgradeCallback = base::OnceCallback<void(UpgradeResult)>;
  // Once per user data directory, after the service's first load of settings.toml (OnConfigFileChanged starts it): MOVES each browser-wide setting that Local State
  // holds changed from its default (and the file does not already set) into the user's settings.toml: one key at a time through the same write as Settings,
  // comments kept, the file created when missing; once a key's write has succeeded and the layer holds it, the key is cleared from Local State, so the file is the
  // only home it has and taking the line out gives Crescent's default. Never written when the file is a link, read-only or broken, or when the config folder is
  // itself a link. Before the first write the keys and their old values go to kUpgradeMovedName and an existing settings.toml is copied to
  // kSettingsBeforeUpgradeName (an older copy is kept). The marker comes LAST, after a success, after nothing to write, or after a permanent refusal: a broken
  // file or a quit in the middle leaves none, and the next launch tries again (safe: it skips keys the file already sets, and clears a key whose line the file
  // already holds with the same value). The outcome is logged once. `done` hears the result (also kAlreadyDone). Needs the Local State given to
  // WrapLocalStateCommandLineStore; without it it does nothing and tells `done` kSkipped. The caller decides whether it may run at all (LocalStateUpgradeAllowed).
  void StartLocalStateUpgrade(const base::FilePath& user_data_dir, UpgradeCallback done = UpgradeCallback());
  // Startup check: a browser-wide key is set in the file but no layer of Local State exists, which means the hunk in ChromeFeatureListCreator is lost.
  void CheckLocalStateLayer();

  // ConfigObserver
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override;
  void OnModeChanged() override;

 private:
  friend class FileSettingsPrefStore;
  friend class base::NoDestructor<FileSettings>;
  FileSettings();
  ~FileSettings() override;

  void Apply(const config::Value& merged);
  void ApplyMode(const config::Mode* mode);
  void PushToStores();
  scoped_refptr<PrefStore> Wrap(scoped_refptr<PrefStore> command_line, config::SettingScope scope);

  struct UpgradeKey {
    raw_ptr<const config::SettingSpec> spec;
    config::PrefValue value;
    base::Value old_value;  // what Local State held, for kUpgradeMovedName
  };
  std::vector<UpgradeKey> LocalStateChanges() const;
  void ClearLeftovers();
  void MaybeRunUpgrade();
  void RunUpgrade();
  void OnUpgradeMarkers(UpgradeCallback done, UpgradeMarkerState markers);
  void OnUpgradeBackups(std::vector<UpgradeKey> keys, UpgradeCallback done, std::string error);
  void WriteUpgradeKeys(std::vector<UpgradeKey> keys, size_t index, UpgradeResult result, UpgradeCallback done);
  void FinishUpgrade(UpgradeResult result, bool set_marker, UpgradeCallback done);
  void ClearMoved();
  // One try at the file. A try that finds the file changed under it is made once more: through Change() (so the key may now go to the Profile) when `profile_prefs`
  // is set, else as another write of the file.
  void ChangeOnce(ProfilePrefsGetter profile_prefs, std::string_view pref, config::PrefValue value, bool retried, base::OnceCallback<void(std::u16string)> done);
  // `writer` is who the history of the config folder names for it, at the second try too.
  void WriteOnce(ProfilePrefsGetter profile_prefs, std::string_view pref, config::PrefValue value, bool retried, ConfigWriter writer, base::OnceCallback<void(std::u16string)> done);

  raw_ptr<ConfigService> service_ = nullptr;
  raw_ptr<PrefService> local_state_ = nullptr;
  bool safe_mode_defaults_ = false;
  bool upgrade_pending_ = false;
  base::FilePath upgrade_dir_;
  UpgradeCallback upgrade_done_;
  std::vector<std::string> moved_;  // keys written to the file whose Local State value is cleared once the layer holds them
  std::map<std::string, base::Value, std::less<>> values_;  // the file's alone
  std::map<std::string, base::Value, std::less<>> mode_values_;
  std::string mode_title_;  // while mode_values_ holds anything
  std::vector<std::string> warnings_;
  std::vector<raw_ptr<FileSettingsPrefStore>> stores_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<FileSettings> weak_factory_{this};
};

}  // namespace crescent

#endif  // CRESCENT_FILE_SETTINGS_H_
