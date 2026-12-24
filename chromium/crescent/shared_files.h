// Copyright 2026 Crescent Authors. MIT License.
// Shared setup files in the browser (docs/plans/v0.2/step-8.md, section 5, row 8.14): what of a BundleHere (native/core/config/bundle.h) no file of the config folder says, and the
// two things a write asks of the browser, the copy in config-backups/ and the quarantine. The files and the writes are native/core/config/bundle_disk.h, the dialogs are
// shared_files_dialog.h. No UI here. POSIX only, like the writes and the quarantine under them.
//
// Two halves. AddLocalState, AddProfile and HomeFolders are for the UI thread and read no disk. AddProfileFile and FactsForSharedFiles block and are for the config service's file sequence.
// AccountHome can block for as long as a server does not answer, and is for a task of its own. Whatever cannot be read is "not known", and the core then adds nothing that could touch it.
#ifndef CRESCENT_SHARED_FILES_H_
#define CRESCENT_SHARED_FILES_H_

#include <sys/types.h>

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
#include "native/core/config/bundle_disk.h"
#include "native/core/config/keybindings_map.h"

class PrefService;

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {

// What the browser knows by itself at one moment, taken on the UI thread and used on the file sequence.
struct SharedFileFacts {
  SharedFileFacts();
  SharedFileFacts(const SharedFileFacts&);
  SharedFileFacts(SharedFileFacts&&) noexcept;
  SharedFileFacts& operator=(const SharedFileFacts&);
  SharedFileFacts& operator=(SharedFileFacts&&) noexcept;
  ~SharedFileFacts();

  std::vector<std::string> themes;                          // that a Profile or a Space asks for
  std::vector<config::KeyChord> keys;                       // of extensions, and saved for a command without an id
  std::optional<std::vector<config::SettingsKey>> saved_keys;  // none until AddLocalState could read them
  std::optional<std::vector<std::string>> search_keywords;  // none: some Profile's are not known
  bool profiles_known = false;                              // every Profile was looked at, or is in profile_files
  std::vector<base::FilePath> profile_files;                // the Preferences of each Profile that is not loaded
  std::vector<std::string> homes;                           // HomeFolders
  std::optional<std::string> account_home;                  // AccountHome, to share. None: not known, and then nothing can be shared
};

// The pref of Chromium that says which extension has which key (prefs::kExtensionCommands; the dialogs check that it is).
inline constexpr char kExtensionKeysPref[] = "extensions.commands";

// The choices that Settings still holds above keybindings.toml.
void AddLocalState(PrefService* local_state, SharedFileFacts& facts);
// The themes and the extension keys of a Profile that is loaded.
void AddProfile(const PrefService* prefs, SharedFileFacts& facts);
// The paths of the home folder that this process was given, each once. `config_home` is the one that the config service goes by.
std::vector<std::string> HomeFolders(const base::FilePath& config_home);
// The home folder that the system's list of users has for `user`, this process's own in the browser: another one than HOME when that was set. None: the list could not be asked, or it
// has no such user, or no full path for it. Blocks: that list can be on a server.
std::optional<std::string> AccountHome(uid_t user);

// The same as AddProfile, from the file of a Profile that is not loaded. A file that is not there says nothing. False: it could not be read.
bool AddProfileFile(const base::FilePath& preferences, SharedFileFacts& facts);
// Everything that LookForBundle and WriteOfBundle ask of their caller.
config::BundleFacts FactsForSharedFiles(SharedFileFacts facts, const base::FilePath& defaults_folder);

// What a write asks of the browser. `file_name` is the shared file's own name, which the approval prompt shows. `encryptor` opens the approvals; without one no code is put aside.
config::BundleHands SharedFileHands(const base::FilePath& config_folder, const base::FilePath& data_folder, const std::string& file_name,
                                    scoped_refptr<const os_crypt_async::Encryptor> encryptor);

}  // namespace crescent

#endif  // CRESCENT_SHARED_FILES_H_
