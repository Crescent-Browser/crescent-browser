// Copyright 2026 Crescent Authors. MIT License.
// What macOS itself says a file is, for an `open` path (crescent/command_actions.h, LookAtCommandPath): names and modes do not say all of it, and some files only point at
// what is opened. macOS only. Every function blocks.
#ifndef CRESCENT_COMMAND_PATH_MAC_H_
#define CRESCENT_COMMAND_PATH_MAC_H_

#include <optional>
#include <string>

#include "base/files/file_path.h"

namespace crescent {

// Whether opening `path` can start something: it is a Finder alias (the system follows it to whatever it points at), or its content type conforms to
// public.executable, com.apple.application, public.script, com.apple.internet-location or com.apple.web-internet-location. True as well when the system cannot say
// what the file is.
bool MacOpenStartsAProgram(const base::FilePath& path);

// Whether `path` is a Finder alias file. A symbolic link is not one.
bool MacIsAliasFile(const base::FilePath& path);

// What the alias at `alias` points at, one step and as the system names it: another alias or a link it names is not followed. Nothing is asked of the person and no volume is
// mounted. Empty when it cannot be resolved that way.
base::FilePath MacAliasHop(const base::FilePath& alias);

// Whether the system calls `path` a location file: its content type conforms to com.apple.internet-location or com.apple.web-internet-location.
bool MacIsLocationFile(const base::FilePath& path);

// The address a location file holds: the URL key of its property list. None when the file cannot be read as one, holds none, or is over 64 KiB.
std::optional<std::string> MacLocationAddress(const base::FilePath& path);

}  // namespace crescent

#endif  // CRESCENT_COMMAND_PATH_MAC_H_
