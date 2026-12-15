// Copyright 2026 Crescent Authors. MIT License.
// Reading a user-data directory for the keychain decision (POSIX): the record
// files, the Profile backups, and the listing the freshness test needs.
// Nothing that can't be read is skipped: a listing that can't be completed is
// not ok, and a Profile that can't be read is an unknown record. Tested on
// temporary directories in keychain_namespace_smoke.
#pragma once
#include <vector>

#include "crescent/keychain_namespace.h"

namespace base {
class FilePath;
}

namespace crescent::keychain {

// The two primaries (R1, R2) in the user-data directory.
inline constexpr char kPrimaryFile[] = "Crescent Keychain";
inline constexpr char kBackupFile[] = "Crescent Keychain Backup";

// A record file: absent only when the lookup itself says it doesn't exist.
Record ReadRecordFile(const base::FilePath& path);

// R4: an early JSON pass over every directory holding a Preferences file; no
// Profile is constructed. Appends one record per Profile that has one, and an
// unknown record for anything that can't be read.
void ReadProfileRecords(const base::FilePath& dir, std::vector<Record>& out);

// The top level, and the entries inside the two directories a never-used
// directory may hold (BrowserMetrics and Crashpad).
Listing ListDirectory(const base::FilePath& dir);

}  // namespace crescent::keychain
