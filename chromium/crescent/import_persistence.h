// Copyright 2026 Crescent Authors. MIT License.
#ifndef CRESCENT_IMPORT_PERSISTENCE_H_
#define CRESCENT_IMPORT_PERSISTENCE_H_
#include <string>
#include <vector>
#include "base/files/file_path.h"
#include "base/values.h"
namespace crescent {
// Read our destination preferences after CommitPendingWrite's barrier. That
// callback alone does not report whether the underlying write succeeded.
// Keys in expected are dotted preference paths, values are exact snapshots.
// VerifyPreferencesAndAbsent: `absent` are dotted paths the file must NOT hold (a preference the round cleared: its old value on disk would mean the clear was never written). `expected` may then be empty.
bool VerifyImportPreferences(const base::FilePath& file,
                             const base::DictValue& expected);
bool VerifyPreferencesAndAbsent(const base::FilePath& file,
                                const base::DictValue& expected,
                                const std::vector<std::string>& absent);
// (Only `name` is read, never the enterprise label that a managed Profile shows instead: the round writes `name`, and the check compares the same field.)
// The Profile Attributes keep a Profile's name and its default-name flag in Local State (profile.info_cache.<folder>.name / .is_using_default_name), apart from the Profile's own preferences. True when the
// file holds exactly `name` and `is_default` for `folder` (a folder name may contain dots, so it is looked up as a key, never as a path).
bool VerifyProfileNameInLocalState(const base::FilePath& local_state_file,
                                   const std::string& folder,
                                   const std::string& name,
                                   bool is_default);
// An Undo receipt of an older build held a fingerprint of each imported login's password and fields (a plain SHA-256, then an HMAC under a sealed key kept in the receipt). Undo no longer removes saved passwords, so
// nothing password-derived may stay in preferences: this removes `login_keys` (the entries), `login_key` (the sealed key) and `logins_unverified`, and counts the logins they named into `logins_added` (a number
// only, which Undo reports as kept). True when the receipt changed; a receipt with none of them is left as it is.
inline constexpr char kLoginsAddedField[] = "logins_added";
bool ScrubLegacyLoginRecords(base::DictValue* record);
}
#endif
