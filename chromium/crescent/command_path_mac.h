// Copyright 2026 Crescent Authors. MIT License.
// What macOS itself says a file is, for an `open` path (crescent/command_actions.h, LookAtCommandPath): names and modes do not say all of it. macOS only.
#ifndef CRESCENT_COMMAND_PATH_MAC_H_
#define CRESCENT_COMMAND_PATH_MAC_H_

#include "base/files/file_path.h"

namespace crescent {

// Whether opening `path` can start something: it is a Finder alias (the system follows it to whatever it points at), or its content type conforms to
// public.executable, com.apple.application, public.script, com.apple.internet-location or com.apple.web-internet-location. True as well when the system cannot say
// what the file is. Blocks.
bool MacOpenStartsAProgram(const base::FilePath& path);

}  // namespace crescent

#endif  // CRESCENT_COMMAND_PATH_MAC_H_
