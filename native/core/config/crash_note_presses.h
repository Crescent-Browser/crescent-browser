// Copyright 2026 Crescent Authors. MIT License.
// Which windows wait for the crash note while the disk is read, for chromium/crescent/crash_note.cc. No clock, no thread and no window of its own, so it is tested here.
//   - One scan at a time: a press while one runs joins it, also when that scan takes longer than anybody waited for it.
//   - One note for all who wait, in the window that was pressed last. When that one has closed, in the one before it.
#pragma once

#include <optional>
#include <utility>
#include <vector>

namespace crescent::config {

template <typename Window>
class CrashNotePresses {
 public:
  // A press in `window`. True when a scan has to be started for it.
  bool Press(Window window) {
    waiting_.push_back(std::move(window));
    return !std::exchange(scanning_, true);
  }
  void ScanEnded() { scanning_ = false; }

  // The window to open the note in, now that there is an answer or nobody waits any longer for one. None when nobody waits, or no window that does is `alive`.
  template <typename Alive>
  std::optional<Window> Take(const Alive& alive) {
    std::vector<Window> windows = std::exchange(waiting_, {});
    for (; !windows.empty(); windows.pop_back()) {
      if (alive(windows.back())) return std::move(windows.back());
    }
    return std::nullopt;
  }

 private:
  std::vector<Window> waiting_;
  bool scanning_ = false;
};

}  // namespace crescent::config
