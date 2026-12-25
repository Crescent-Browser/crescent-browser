// Copyright 2026 Crescent Authors. MIT License.
// The home folder of an account, for what may not name it when it leaves this computer: shared files (shared_files.h) and entry sync (config_entries.cc). POSIX only.
#ifndef CRESCENT_ACCOUNT_HOME_H_
#define CRESCENT_ACCOUNT_HOME_H_

#include <sys/types.h>

#include <optional>
#include <string>

namespace crescent {

// The home folder that the system's list of users has for `user`, this process's own in the browser: another one than HOME when that was set. None: the list could not be asked, or it
// has no such user, or no full path for it. Blocks: that list can be on a server.
std::optional<std::string> AccountHome(uid_t user);

}  // namespace crescent

#endif  // CRESCENT_ACCOUNT_HOME_H_
