// Copyright 2026 Crescent Authors. MIT License.
// The updater's few Local State preferences (the browser's, not any Profile's).
#ifndef CRESCENT_UPDATER_UPDATER_PREFS_H_
#define CRESCENT_UPDATER_UPDATER_PREFS_H_

class PrefRegistrySimple;

namespace crescent::updater {

// A random string made once per installation and never synced: it places this installation in a staged rollout.
inline constexpr char kSaltPref[] = "crescent.updater.salt";
// The version whose sidebar row the person dismissed.
inline constexpr char kDismissedVersionPref[] = "crescent.updater.dismissed_version";
// The manifest build number of the release this installation was updated to, and that release's version: the installed build is known only
// while the running version equals the second (a build that was not installed by the updater does not know its number).
inline constexpr char kInstalledBuildPref[] = "crescent.updater.installed_build";
inline constexpr char kInstalledBuildVersionPref[] = "crescent.updater.installed_build_version";

void RegisterUpdaterLocalStatePrefs(PrefRegistrySimple* registry);

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_UPDATER_PREFS_H_
