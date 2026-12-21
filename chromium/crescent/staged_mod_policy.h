// Copyright 2026 Crescent Authors. MIT License.
// What Chromium is told about a mod's folder when it asks whether an unpacked extension may load or be active (v0.2 step 7, PR 13).
//
// The staging folder of a Profile ("Crescent Mods", under the Profile's folder) is closed both ways: an extension whose resolved folder is inside any staging folder is refused,
// whether developer mode is on or off, unless the mods engine of that Profile has a LIVE RECORD for it. A record is (Profile, extension id, the exact staged folder, its content
// hash, the engine's generation of the mod). It exists while the mod is meant to be on and that generation is the current one; the engine takes it back when the mod is turned
// off, changes, is removed or is uninstalled. While it exists every question that matches it exactly is answered yes: the first load, the check when the extension is added, a
// later enable, a refresh of the policy, a toggle of developer mode. A question that does not match it (another folder, another id, another Profile, no record) is refused.
//
// Two places ask. Crescent's management-policy provider (mods_service.cc) answers UserMayLoad and MustRemainDisabled where Chromium acts, in Chromium's install checks before
// anything is written. The hook of 0015-mods-load.patch (ExtensionManagement::IsAllowedByUnpackedDeveloperModePolicy) asks JudgeStagedExtension: it is what lets an authorized
// staged copy run with developer mode off, and what refuses a staged extension at Chromium's start, before the provider exists.
//
// "Staged" is a shape of the path, not a list of folders the engines have told: any resolved path that has a component named like the staging folder is one, for every Profile and
// every user-data folder, from the first moment of the browser, before any engine has started (config::IsStagingPath). Nothing here looks at the file system, so it may be asked
// on the UI thread. UI thread only.
#ifndef CRESCENT_STAGED_MOD_POLICY_H_
#define CRESCENT_STAGED_MOD_POLICY_H_

#include <stdint.h>

#include <string>

#include "base/files/file_path.h"

namespace crescent {

enum class StagedModVerdict {
  kNotStaged,   // not inside a staging folder: nothing here applies
  kAuthorized,  // inside, and a live record matches it exactly
  kRefused,     // inside, and no live record matches
};

// What the engine says is allowed.
struct StagedModRecord {
  StagedModRecord();
  StagedModRecord(const StagedModRecord&);
  StagedModRecord& operator=(const StagedModRecord&);
  ~StagedModRecord();
  std::string extension_id;
  base::FilePath folder;  // <staging folder>/<mod id>/<content hash>, as the file system names it
  std::string hash;
  uint64_t generation = 0;
};

// Whether the resolved path is inside a staging folder (by its shape).
bool IsStagedPath(const base::FilePath& path);

// Makes the record live, replacing the one the extension had. `profile_path` is the original Profile's folder (the key). False (and nothing is recorded) unless the folder is
// <...>/Crescent Mods/<mod id>/<64 hex digits that are `hash`> and the extension id is the one that mod has.
bool AuthorizeStagedMod(const base::FilePath& profile_path, const StagedModRecord& record);
// Takes the extension's record back, of whatever generation.
void RevokeStagedMod(const base::FilePath& profile_path, const std::string& extension_id);
// Takes it back only if it is of this generation (a stale completion must not remove a newer record).
void RevokeStagedModOfGeneration(const base::FilePath& profile_path, const std::string& extension_id, uint64_t generation);
// Whether the extension has a live record now.
bool HasStagedModRecord(const base::FilePath& profile_path, const std::string& extension_id);
// Forgets every record of the Profile.
void ForgetStagedMods(const base::FilePath& profile_path);

// The question of the hook: not staged, or staged and a live record matches this folder and id exactly, or staged and nothing does.
StagedModVerdict JudgeStagedExtension(const base::FilePath& profile_path, const base::FilePath& extension_path, const std::string& extension_id);

// The question of the provider: true for anything that is not staged; for a staged extension, only when a live record matches it exactly AND Crescent installed that id
// (`owned_by_engine`: the id is in the Profile's list of the extension ids the mods service installed).
bool StagedModMayLoad(const base::FilePath& profile_path, const base::FilePath& extension_path, const std::string& extension_id, bool owned_by_engine);

}  // namespace crescent

#endif  // CRESCENT_STAGED_MOD_POLICY_H_
