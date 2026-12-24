// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/shared_files.h"

#include <pwd.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>

#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/pref_service.h"
#include "crescent/code_trust.h"
#include "crescent/command_file_entries.h"
#include "crescent/command_registry.h"
#include "crescent/config_history.h"
#include "crescent/config_sync_files.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/superboost_read.h"
#include "crescent/theme_files.h"
#include "crescent/themes.h"
#include "crescent/workspace_registry.h"
#include "native/core/config/code_quarantine.h"
#include "native/core/fs/fs.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/accelerators/command.h"
#include "ui/events/keycodes/keyboard_codes.h"

namespace crescent {

namespace {

// Chromium's own files of preferences are far below this.
constexpr size_t kMaxPreferencesBytes = 64u * 1024 * 1024;
constexpr size_t kMaxAccountBytes = 1024u * 1024;  // of one line of the system's list of users

void AddHome(const std::string& path, std::vector<std::string>& homes) {
  if (path.starts_with('/') && std::find(homes.begin(), homes.end(), path) == homes.end()) homes.push_back(path);
}

// Every text under a key called "theme", or "light_theme" and the like, however deep: a Space's look has "theme" today, and one for the dark would be seen here too.
void ThemesNamedIn(const base::Value& value, bool named, std::vector<std::string>& themes) {
  if (value.is_string()) {
    if (named) themes.push_back(value.GetString());
  } else if (value.is_list()) {
    for (const base::Value& item : value.GetList()) ThemesNamedIn(item, named, themes);
  } else if (value.is_dict()) {
    for (const auto entry : value.GetDict()) {
      ThemesNamedIn(entry.second, named || entry.first == "theme" || entry.first.ends_with("_theme"), themes);
    }
  }
}

// `value` is Chromium's "extensions.commands": {"mac:Command+Shift+Y": {"extension": …}}. A key that Chromium cannot read does nothing, and one that keybindings.toml has no name
// for can be in no shared file.
void ExtensionKeysIn(const base::Value& value, std::vector<config::KeyChord>& keys) {
  if (!value.is_dict()) return;
  const std::string platform = ui::Command::CommandPlatform() + ":";
  for (const auto entry : value.GetDict()) {
    const std::string_view key = entry.first;
    if (!key.starts_with(platform)) continue;
    const ui::Accelerator accelerator = ui::Command::StringToAccelerator(key.substr(platform.size()));
    if (accelerator.key_code() == ui::VKEY_UNKNOWN) continue;
    if (const std::optional<config::KeyChord> chord = ChordForAccelerator(accelerator)) keys.push_back(*chord);
  }
}

void AddAsks(const base::Value* theme, const base::Value* spaces, const base::Value* extension_keys, SharedFileFacts& facts) {
  if (theme) ThemesNamedIn(*theme, /*named=*/true, facts.themes);
  if (spaces) ThemesNamedIn(*spaces, /*named=*/false, facts.themes);
  if (extension_keys) ExtensionKeysIn(*extension_keys, facts.keys);
}

// A file of the config folder has just got its name, with its path below that folder and its bytes: the history then says "shared file" for the change, and not "a file edit".
void NoteSharedFileWrite(const std::string& path, const std::string& bytes) {
  NoteConfigWrite(path, bytes, config::HistorySource::kSharedFile);
}

}  // namespace

SharedFileFacts::SharedFileFacts() = default;
SharedFileFacts::SharedFileFacts(const SharedFileFacts&) = default;
SharedFileFacts::SharedFileFacts(SharedFileFacts&&) noexcept = default;
SharedFileFacts& SharedFileFacts::operator=(const SharedFileFacts&) = default;
SharedFileFacts& SharedFileFacts::operator=(SharedFileFacts&&) noexcept = default;
SharedFileFacts::~SharedFileFacts() = default;

void AddLocalState(PrefService* local_state, SharedFileFacts& facts) {
  facts.saved_keys.reset();
  if (!local_state) return;
  // SettingsKeysForFile gives an empty list for choices that it cannot read.
  const std::optional<std::vector<ShortcutOverride>> overrides = ReadShortcutOverrides(local_state);
  if (!overrides) return;
  facts.saved_keys = SettingsKeysForFile(local_state);
  for (const ShortcutOverride& one : *overrides) {
    if (!one.accelerator || CommandStringId(one.command)) continue;
    if (const std::optional<config::KeyChord> chord = ChordForAccelerator(*one.accelerator)) facts.keys.push_back(*chord);
  }
}

void AddProfile(const PrefService* prefs, SharedFileFacts& facts) {
  const auto value = [prefs](const char* name) -> const base::Value* {
    const PrefService::Preference* const pref = prefs ? prefs->FindPreference(name) : nullptr;
    return pref ? pref->GetValue() : nullptr;
  };
  AddAsks(value(kThemePref), value(kWorkspaceRegistryPref), value(kExtensionKeysPref), facts);
}

std::vector<std::string> HomeFolders(const base::FilePath& config_home) {
  std::vector<std::string> homes;
  AddHome(base::Environment::Create()->GetVar("HOME").value_or(std::string()), homes);
#if BUILDFLAG(IS_MAC)
  AddHome(base::GetHomeDir().AsUTF8Unsafe(), homes);  // elsewhere it is HOME again, or the folder for temporary files when there is none
#endif
  AddHome(config_home.AsUTF8Unsafe(), homes);
  return homes;
}

std::optional<std::string> AccountHome(uid_t user) {
  std::vector<char> buffer(1024);
  passwd entry;
  passwd* found = nullptr;
  int error = getpwuid_r(user, &entry, buffer.data(), buffer.size(), &found);
  while (error == ERANGE && buffer.size() < kMaxAccountBytes) {
    buffer.resize(buffer.size() * 2);
    error = getpwuid_r(user, &entry, buffer.data(), buffer.size(), &found);
  }
  if (error != 0 || !found || !found->pw_dir) return std::nullopt;
  const std::string home = found->pw_dir;
  if (!home.starts_with('/') || home.find_first_not_of('/') == std::string::npos) return std::nullopt;  // "/" is in every path, and says nothing
  return home;
}

bool AddProfileFile(const base::FilePath& preferences, SharedFileFacts& facts) {
  std::string text;
  switch (fs::ReadRegularFile(preferences.value(), kMaxPreferencesBytes, &text)) {
    case fs::ReadOutcome::kOk: break;
    case fs::ReadOutcome::kAbsent: return fs::KindOf(preferences.value()) == fs::PathKind::kAbsent;  // a link that leads nowhere is not "not there"
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kTooLarge:
    case fs::ReadOutcome::kFailed: return false;
  }
  const std::optional<base::DictValue> prefs = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!prefs) return false;
  AddAsks(prefs->FindByDottedPath(kThemePref), prefs->FindByDottedPath(kWorkspaceRegistryPref), prefs->FindByDottedPath(kExtensionKeysPref), facts);
  return true;
}

config::BundleFacts FactsForSharedFiles(SharedFileFacts facts, const base::FilePath& defaults_folder) {
  bool profiles_known = facts.profiles_known;
  for (const base::FilePath& file : facts.profile_files) {
    if (!AddProfileFile(file, facts)) profiles_known = false;
  }
  config::BundleFacts out;
  out.os = SuperBoostOs();
  // Exactly what the config service gives ResolveCommands for commands.jsonc.
  config::CommandContext context;
  context.windows = out.os == config::Os::kWindows;
  out.command_context = std::move(context);
  if (profiles_known) out.themes_in_use = std::move(facts.themes);
  if (profiles_known && facts.saved_keys) out.keys_in_use = std::move(facts.keys);
  out.search_keywords = std::move(facts.search_keywords);
  out.saved_keys = std::move(facts.saved_keys);
  out.site_normalizer = CommandSiteNormalizer();
  out.is_public_suffix = &SuperBoostIsPublicSuffix;
  out.shipped_themes = ReadShippedThemes(defaults_folder).files;
  // HOME alone is not enough: it can be set to something else, and the files may have the path that the account has.
  if (facts.account_home) {
    AddHome(*facts.account_home, facts.homes);
    out.homes = std::move(facts.homes);
  }
  return out;
}

config::BundleHands SharedFileHands(const base::FilePath& config_folder, const base::FilePath& data_folder, const std::string& file_name,
                                    scoped_refptr<const os_crypt_async::Encryptor> encryptor) {
  config::BundleHands hands;
  hands.keep_copy = [config_folder](const std::string& file) { return KeepConfigCopy(config_folder, file, base::Time::Now()).Ok(); };
  hands.put = [config_folder, data_folder, file_name, encryptor = std::move(encryptor)](const config::BundleReview& review, const std::string& folder) -> std::string {
    if (!encryptor) return "the browser's keys are not ready, so your approvals could not be read";
    CodeTrust trust(data_folder, config_folder, encryptor);
    const config::QuarantinePut put = trust.PutFromSharedFile(review.kind, review.id, folder, file_name, review.hash, base::Time::Now());
    if (put.ok) return std::string();
    return put.problems.empty() ? std::string("it could not be put aside") : put.problems.front();
  };
  hands.note = &NoteSharedFileWrite;
  return hands;
}

}  // namespace crescent
