// Copyright 2026 Crescent Authors. MIT License.
// Windows: a browser that has just crashed keeps the files it writes to itself until Windows has ended all of its process, which can take
// seconds on a busy computer. Started again in that time, the last session would count as unreadable, and an older one would come back.
#pragma once

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"

namespace crescent {

// How long after its start (the first file asked about) a browser waits for the files of the one before it, all of them together.
inline constexpr base::TimeDelta kHeldFilesWait = base::Seconds(20);

// Waits (on a sequence that may block) while another program keeps `path` to itself, as long as this browser has only just started.
// Returns whether it is still held. Later in the run it only looks: a file held then is not the crashed browser's.
inline bool WaitWhileHeld(const base::FilePath& path) {
  static const base::TimeTicks end = base::TimeTicks::Now() + kHeldFilesWait;  // (one end for the whole run, also when the clock is set)
  for (;;) {
    base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
    if (file.IsValid() || file.error_details() != base::File::FILE_ERROR_IN_USE) return false;
    if (base::TimeTicks::Now() >= end) return true;
    base::PlatformThread::Sleep(base::Milliseconds(50));
  }
}

}  // namespace crescent
