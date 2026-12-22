// Copyright 2026 Crescent Authors. MIT License.
// The history of a Profile, as history_source.h asks for it (v0.2 step 7, row 23): Chromium's HistoryService of that Profile, on this computer. It writes nothing.
#ifndef CRESCENT_HISTORY_SOURCE_BROWSER_H_
#define CRESCENT_HISTORY_SOURCE_BROWSER_H_

#include <memory>

#include "crescent/history_source.h"

class Profile;

namespace crescent {

// Null for a Private or Guest Profile, and for a Profile with no history.
std::unique_ptr<HistorySource> MakeHistorySource(Profile* profile);

}  // namespace crescent

#endif  // CRESCENT_HISTORY_SOURCE_BROWSER_H_
