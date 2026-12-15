// Copyright 2026 Crescent Authors. MIT License.
// While Welcome's import writes into the default Profile itself (import_default_policy.h), what reads that Profile to sync or publish it must wait, as it does while a session restores
// (profile_restoring.h): a half-written library would otherwise reach the Hub. Held from the first write until the commit is on disk (saved, and read back); cleared by the commit or by the rollback.
//
// Two memories: the set below (this process) and the Profile's prefs (`crescent.import_in_place`, phase "reserved"). A reservation that is still in the prefs when no import is running in this process is an
// import the browser quit or crashed in: the Profile is held back from sync until it has been rolled back (RecoverInPlaceImport, called when the Profile's first window starts and when Welcome opens).
#ifndef CRESCENT_IMPORT_IN_PLACE_GATE_H_
#define CRESCENT_IMPORT_IN_PLACE_GATE_H_

#include <string>

#include "base/files/file_path.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_service.h"
#include "crescent/workspace_prefs.h"

namespace crescent {

// The set lives in browser_import_view.cc (one copy: a mutable static in a header would be duplicated per shared library).
void SetImportInPlaceActive(const base::FilePath& profile_path, bool active);
// An import into this Profile is running in this process.
bool ImportInPlaceRunning(const Profile* profile);
// The Profile is held back from sync: an import is running, or a reservation from an import that never committed is waiting to be rolled back.
inline bool ImportInPlaceActive(const Profile* profile) {
  if (!profile) return false;
  if (ImportInPlaceRunning(profile)) return true;
  const std::string* phase = profile->GetPrefs()->GetDict(kImportInPlacePref).FindString("phase");
  return phase && *phase == "reserved";
}
// Rolls back a reservation that never committed (browser_import_view.cc). Safe to call at any time: it does nothing when there is none, or when an import is running.
void RecoverInPlaceImport(Profile* profile);

}  // namespace crescent

#endif  // CRESCENT_IMPORT_IN_PLACE_GATE_H_
