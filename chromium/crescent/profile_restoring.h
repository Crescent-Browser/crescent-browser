// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_restore.h"
#include "crescent/crash_recovery.h"
#include "crescent/import_in_place_gate.h"

namespace crescent {

// Whether a Profile's windows are still being brought back: by session restore,
// or by the start after an unclean exit putting its pins back (crash_recovery.h).
// What reads a Profile's windows to publish them (Mac sync, phone sync) waits
// while this is true: until the pins are there it would publish a Profile
// without them, and a removal below the mass-removal threshold reaches the Hub
// as real deletions.
inline bool ProfileIsRestoring(const Profile* profile) {
  // (Also while Welcome's import writes into this very Profile: import_in_place_gate.h.)
  return SessionRestore::IsRestoring(profile) || CrashPinsRestoreActive(profile->GetPath().AsUTF8Unsafe()) || ImportInPlaceActive(profile);
}

}  // namespace crescent
