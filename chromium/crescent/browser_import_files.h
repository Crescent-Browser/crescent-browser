// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <string>
#include <vector>
#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
namespace crescent {
class SourceSafeStorage;
struct ImportSnapshotBytes {
  std::string json, instance, error;
  bool source_running = false;  // The source held its lock while read.
};
// Blocking read-only intake. No SQLite source opens, locks or credential files.
// No parsing runs here; the caller sends the bytes to a sandboxed utility.
// Files a browser keeps only encrypted are decrypted here, so the source's
// key never leaves this process: that may show macOS's Keychain prompt for
// "<Browser> Safe Storage" (see source_safe_storage.h and SourceNeedsKey).
// `key` is the source's Safe Storage key shared with the import's later steps;
// null makes one for this read.
ImportSnapshotBytes ReadBrowserImportSnapshot(const base::FilePath& selected,
                                              const std::string& browser,
                                              scoped_refptr<SourceSafeStorage> key);
// Whether reading `selected` will ask the Keychain for the source's key: some
// Profile keeps its bookmarks or session files only encrypted. Existence and
// times only; blocking. Lets the UI say so before macOS asks.
bool SourceNeedsKey(const base::FilePath& selected, const std::string& browser);
// The bytes of source Profile `profile_key`'s "Favicons" database (empty for a
// browser without one, or a missing, linked, over-large or busy file). Read
// without opening it as a database or locking it, and only while its browser
// isn't writing it; the sandboxed parser decodes it (see favicon_import.h).
std::string ReadSourceFavicons(const base::FilePath& selected, const std::string& browser,
                               const std::string& profile_key);
// The bytes of source Profile `profile_key`'s saved-password databases ("Login
// Data", and "Login Data For Account" where Chrome keeps passwords saved to
// the person's Google Account), read like the Favicons file: never opened as a
// database here; the sandboxed parser reads them (see login_import.h). None
// for a browser without them, or a missing, linked or over-large file.
struct LoginDataFiles {
  LoginDataFiles();
  LoginDataFiles(LoginDataFiles&&);
  LoginDataFiles& operator=(LoginDataFiles&&);
  ~LoginDataFiles();
  std::vector<std::string> databases;
  bool busy = false;  // One was left out: its browser kept writing it.
};
LoginDataFiles ReadSourceLoginData(const base::FilePath& selected, const std::string& browser,
                                   const std::string& profile_key);
}
