// Copyright 2026 Crescent Authors. MIT License.
// live-folders.toml in the browser (v0.2 step 3, PR 3.8): the Live Folders that a person's own programs fill.
//
// The reading of the file, of what a program prints, the retry times and the failure words are in native/core/config/live_folders_map.h, and what a folder holds and says
// is in crescent/live_script_state.h; this holds the file's entries as the browser's one config service last read them, tells the windows when they change, and tells the
// service what to write in config-status.json (`programs`, with the kind live_folder, and `liveFolders`). What is done with the entries (making the folders, running the
// programs) is crescent/live_folder_engine.h, over the browser's windows in crescent/live_folders.cc.
//
// The entries are checked once, on the config service's file sequence (ConfigService::live_folders_resolved), with local/live-folders.toml laid
// over the shared file; nothing here checks them again.
#ifndef CRESCENT_LIVE_FOLDER_FILE_ENTRIES_H_
#define CRESCENT_LIVE_FOLDER_FILE_ENTRIES_H_

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "crescent/config_service.h"
#include <native/core/config/live_folders_map.h>
#include <native/core/config/program_status.h>

namespace crescent {

class LiveFolderFileEntries : public ConfigObserver {
 public:
  static LiveFolderFileEntries& Get();
  LiveFolderFileEntries(const LiveFolderFileEntries&) = delete;
  LiveFolderFileEntries& operator=(const LiveFolderFileEntries&) = delete;

  // Follows `service`'s live-folders.toml from now on (its current value is taken at once when it has been loaded).
  void Attach(ConfigService* service);
  // Stops following `service` (a different one stays attached). The entries stay until the next attach.
  void Detach(ConfigService* service);
  // Tests only: no service, no entries.
  void ResetForTesting();
  // Tests only: these entries, as if the service had read them.
  void SetResolvedForTesting(config::LiveFoldersResolved resolved);

  // The tables that read cleanly, and what is wrong with the rest of the file. Empty with no config folder (safe mode, or none chosen): only the shipped default is read, and
  // it declares none.
  const config::LiveFoldersResolved& resolved() const { return resolved_; }
  const config::LiveFolderEntry* Find(std::string_view id) const { return resolved_.Find(id); }
  // Whether the file has been read once (an empty or missing file counts); until then the entries are empty because nothing is known yet.
  bool loaded() const { return loaded_; }

  // Where `file`, which declares an entry (config::LiveFolderEntry::file), is, as the runner is told (`declared_in`): empty when there is no config folder.
  base::FilePath DeclaringFile(const std::string& file) const;

  // `callback` runs after the entries or their warnings changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);

  // A Profile says what its Live Folders came to (`profile_key` is anything that names the Profile: its path). The service is told every Profile's folders together, in the
  // order the Profiles were first heard of, as `liveFolders`; a Profile that says nothing lists none.
  void ReportFolders(const std::string& profile_key, std::vector<config::LiveFolderStatus> folders);
  // The full path of the program of entry `id` as the runner resolved it, so that its last run is shown with it in `programs` (config::LastRunIsOf).
  void NoteProgramPath(const std::string& id, const std::string& resolved);
  // Tells the service which programs the entries declare, with why one does not run (Run my programs is off, or it waits for a place of this computer). Called when the entries
  // change, when a program has been run, and by the folders' timer, which sees a change of the switch.
  void DeclarePrograms();

  // ConfigObserver
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override;

 private:
  friend class base::NoDestructor<LiveFolderFileEntries>;
  LiveFolderFileEntries();
  ~LiveFolderFileEntries() override;

  // Returns whether the entries or their warnings are different from before.
  bool Apply(const config::LiveFoldersResolved& resolved);
  void TellStatuses();

  raw_ptr<ConfigService> service_ = nullptr;
  config::LiveFoldersResolved resolved_;
  bool loaded_ = false;
  base::RepeatingClosureList subscribers_;
  std::vector<std::string> profile_order_;
  std::map<std::string, std::vector<config::LiveFolderStatus>> folders_;
  std::map<std::string, std::string> program_paths_;
  SEQUENCE_CHECKER(sequence_checker_);
};

}  // namespace crescent

#endif  // CRESCENT_LIVE_FOLDER_FILE_ENTRIES_H_
