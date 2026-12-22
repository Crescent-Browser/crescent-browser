// Copyright 2026 Crescent Authors. MIT License.
// What `crescent mods add` and `crescent mods update` do in the browser (v0.2 step 7, PR 14): read a folder, or clone a git repository into a temporary folder of the
// browser's own, and put what is there into quarantine through CodeTrust (code_trust.h). That is all: nothing here approves, installs or turns on, and it makes no click.
// A person reviews what waits in Settings > Mods.
//
// git runs as a program of its own, with no configuration but the arguments given here: no hooks, no submodules, no templates, no password asked or looked up, one protocol
// (https; the smoke names another), a time and a size limit, and the .git folder removed before anything reads what it fetched.
//
// Everything here blocks, and is called on one sequence at a time. POSIX only, like the quarantine.
#ifndef CRESCENT_MODS_ADD_H_
#define CRESCENT_MODS_ADD_H_

#include <stddef.h>
#include <stdint.h>

#include <string>

#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
#include "base/time/time.h"
#include "components/os_crypt/async/common/encryptor.h"

namespace crescent {

struct ModFetchOptions {
  ModFetchOptions();
  ModFetchOptions(const ModFetchOptions&);
  ModFetchOptions& operator=(const ModFetchOptions&);
  ~ModFetchOptions();
  std::string allowed_protocol = "https";  // the smoke clones a repository of its own with "file"
  base::TimeDelta time_limit = base::Seconds(60);
  uint64_t max_bytes = uint64_t{64} * 1024 * 1024;  // everything in the clone, .git included
  size_t max_entries = 20000;
  base::FilePath git;  // empty: the system's git
};

struct ModAddRequest {
  ModAddRequest();
  ModAddRequest(const ModAddRequest&);
  ModAddRequest& operator=(const ModAddRequest&);
  ~ModAddRequest();
  std::string source;     // `mods add`: a folder or an address
  std::string update_id;  // `mods update`: the mod; `source` is empty then
  base::FilePath data_folder;
  base::FilePath config_folder;
};

struct ModAddResult {
  ModAddResult();
  ModAddResult(const ModAddResult&);
  ModAddResult& operator=(const ModAddResult&);
  ~ModAddResult();
  bool ok = false;
  std::string error;  // when not ok, one sentence
  std::string id, name, hash;
  std::string from;  // the folder or the address it was read from
  bool already_waiting = false;
};

ModAddResult AddModToQuarantine(const ModAddRequest& request, scoped_refptr<const os_crypt_async::Encryptor> encryptor, const ModFetchOptions& options);

// The browser is closing: every git that runs is killed with its process group, and no other starts. Any thread.
void KillModFetches();

}  // namespace crescent

#endif  // CRESCENT_MODS_ADD_H_
