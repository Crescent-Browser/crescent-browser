// Copyright 2026 Crescent Authors. MIT License.
// Which mode is on (modes/<id>.toml): a Local State string, this computer's alone. It is no file's and is never synced or exported. Registered with the other
// Local State preferences (workspace_prefs.h); read and written by the config service's browser half.
#ifndef CRESCENT_MODE_PREF_H_
#define CRESCENT_MODE_PREF_H_

namespace crescent {

inline constexpr char kActiveModePref[] = "crescent.mode.active";  // a mode's id; empty: no mode

}  // namespace crescent

#endif  // CRESCENT_MODE_PREF_H_
