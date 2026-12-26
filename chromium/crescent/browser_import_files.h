// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
namespace crescent {
class SourceSafeStorage;
struct ImportSourceInfo;
// The folders browsers keep their data under on this computer; those of
// another platform are empty.
struct ImportFolders {
  ImportFolders();
  ImportFolders(const ImportFolders&);
  ImportFolders(ImportFolders&&);
  ImportFolders& operator=(ImportFolders&&);
  ~ImportFolders();
  base::FilePath support;  // macOS: ~/Library/Application Support.
  base::FilePath local;    // Windows: %LOCALAPPDATA%.
  base::FilePath roaming;  // Windows: %APPDATA%.
};
ImportFolders SystemImportFolders();
// `source`'s usual data folder: empty when none is known on this platform, or
// for a packaged app that isn't installed. Looks for a packaged app's folder,
// so call it where blocking is allowed.
base::FilePath UsualSourceFolder(const ImportSourceInfo& source, const ImportFolders& folders);
// Where the folder picker starts, from paths alone (no file is looked at):
// empty leaves it to the system, as on macOS.
base::FilePath SourcePickerStart(const ImportSourceInfo& source, const ImportFolders& folders);
// The usual folder as a person reads it ("%LOCALAPPDATA%\Google\Chrome\User
// Data"), or empty when none is known on this platform.
std::string UsualSourceFolderWords(const ImportSourceInfo& source);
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
// Whether `source`'s saved passwords are offered: it keeps them encrypted with a
// key, and not on a PC, where that key can't be had.
bool ImportOffersPasswords(const ImportSourceInfo& source);
namespace internal {
// Whether a source read would open `file` with `folder` the one picked: on
// Windows not when it really lies outside that folder. Without the checks of
// links that come before, so a smoke can see this one.
bool SourceFileOpensForTesting(const base::FilePath& folder, const base::FilePath& file);
// Windows only. `hook` runs between the two reads of a database being copied,
// so a smoke can write to it there; null, as in the product, for none.
void SetBetweenDatabaseReadsForTesting(void (*hook)(const base::FilePath& database));
}  // namespace internal
// The bytes of source Profile `profile_key`'s "Favicons" database (empty for a
// browser without one, or a missing, linked, over-large or busy file). Read
// without opening it as a database or locking it, and only while its browser
// isn't writing it; the sandboxed parser decodes it (see favicon_import.h).
std::string ReadSourceFavicons(const base::FilePath& selected, const std::string& browser,
                               const std::string& profile_key);
// Page icons as the source keeps them, read off the UI thread for the sandboxed parser; nothing is decoded here. `pages` are the import's pages: (the source's own id of the
// item, the page's address). Arc keeps a small PNG for each sidebar item in "SidebarItemsFaviconCache", named by the MD5 of the item's id (its Favicons database knows only the
// few pages that were visited lately); `pictures` holds each different picture once, and `picture_of` says which picture a page has. `database` is ReadSourceFavicons' answer.
struct SourcePageIcons {
  SourcePageIcons();
  SourcePageIcons(SourcePageIcons&&);
  SourcePageIcons& operator=(SourcePageIcons&&);
  ~SourcePageIcons();
  std::map<std::string, std::string> pictures;    // id → PNG bytes
  std::map<std::string, std::string> picture_of;  // page address → picture id
  std::string database;
};
SourcePageIcons ReadSourcePageIcons(const base::FilePath& selected, const std::string& browser, const std::string& profile_key,
                                    const std::vector<std::pair<std::string, std::string>>& pages);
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
