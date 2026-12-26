// Copyright 2026 Crescent Authors. MIT License.
// Windows: a browser that has just crashed keeps the files it writes to itself until Windows has ended all of its process, which can take
// seconds on a busy computer. Started again in that time, the last session would count as unreadable, and an older one would come back.
#pragma once

#include <algorithm>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"

namespace crescent {

// How long after its start (the first file asked about) a browser waits for the files of the one before it, all of them together.
inline constexpr base::TimeDelta kHeldFilesWait = base::Seconds(20);
// How long it waits for any one file, also later: a Profile opened again just after its last window closed may still be putting its files away.
inline constexpr base::TimeDelta kHeldFileWait = base::Seconds(2);

// Waits (on a sequence that may block) while `path` is kept from everybody else, longer when this browser has only just started. Returns
// whether it is still held.
inline bool WaitWhileHeld(const base::FilePath& path) {
  // (one end for all files after the start; ticks, as the clock may be set)
  static const base::TimeTicks start_end = base::TimeTicks::Now() + kHeldFilesWait;
  const base::TimeTicks end = std::max(start_end, base::TimeTicks::Now() + kHeldFileWait);
  for (;;) {
    base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
    if (file.IsValid() || file.error_details() != base::File::FILE_ERROR_IN_USE) return false;
    if (base::TimeTicks::Now() >= end) return true;
    base::PlatformThread::Sleep(base::Milliseconds(50));
  }
}

}  // namespace crescent
