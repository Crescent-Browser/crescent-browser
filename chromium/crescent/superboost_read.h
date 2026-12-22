// Copyright 2026 Crescent Authors. MIT License.
// Reads the SuperBoost folders of the config folder (v0.2 step 6, PR 5): <config folder>/superboosts/<id>/ with boost.toml, style.css, zap.css and script.js. The rules
// are the portable core's (native/core/config/boost_files.h) and the entries' (superboost_plan.h); this lists the folders, reads the files and keeps the last good version
// of a boost whose files stop reading cleanly. It never writes, and never waits on a pipe in a file's place (read_regular_file.h). A linked folder or file is followed.
#ifndef CRESCENT_SUPERBOOST_READ_H_
#define CRESCENT_SUPERBOOST_READ_H_

#include <string_view>

#include "base/files/file_path.h"
#include "crescent/superboost_plan.h"

namespace crescent {

// Whether `host` is a public suffix, with private registries included, as config::BoostSuffixCheck asks (Chromium's own list).
bool SuperBoostIsPublicSuffix(std::string_view host);

// The system boost.toml's keys are read for.
config::Os SuperBoostOs();

// Reads every boost of `config_folder` (empty: none). `before` is the last answer: a boost whose files do not read cleanly keeps its version in it, and a boost whose
// folder is gone is left out. When superboosts/ is there and cannot be listed the answer is `before` with `folder_error` set, and nothing is lost. Each boost's status says
// whether its boost.toml can be written (`home` is the person's home folder, above which a link does not count). May block.
SuperBoostSnapshot ReadSuperBoosts(const base::FilePath& config_folder, config::Os os, const SuperBoostSnapshot& before, const base::FilePath& home = base::FilePath());

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_READ_H_
