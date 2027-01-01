// Copyright 2026 Crescent Authors. MIT License.
// Lays the sound of several sources on the time of the film: each piece goes where it was heard, silence where nothing came, and a pause of the recording is left out. Only numbers.
#ifndef CRESCENT_PAGE_RECORDING_MIX_H_
#define CRESCENT_PAGE_RECORDING_MIX_H_

#include <stdint.h>

#include <deque>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "base/time/time.h"

namespace crescent {

inline constexpr int kRecordingSoundRate = 48000;
inline constexpr int kRecordingSoundChannels = 2;

// Any thread. Sound is left and right by turns, at kRecordingSoundRate, from -1 to 1.
class RecordingMix : public base::RefCountedThreadSafe<RecordingMix> {
 public:
  explicit RecordingMix(base::TimeTicks now);
  RecordingMix(const RecordingMix&) = delete;
  RecordingMix& operator=(const RecordingMix&) = delete;

  // `at` is when its first sample was heard. A piece follows the one before of its source without a seam when their times nearly meet: a sound card's clock is not the computer's.
  void Add(int source, base::TimeTicks at, base::span<const float> sound);
  void Forget(int source);

  void Begin(base::TimeTicks at);
  // Twice is the same as once.
  void Pause(base::TimeTicks at);
  void Resume(base::TimeTicks at);
  // What comes next in the film, up to what was heard at `until`, or to the pause before that.
  std::vector<float> Take(base::TimeTicks until);

 private:
  friend class base::RefCountedThreadSafe<RecordingMix>;
  ~RecordingMix();

  struct Source {
    Source();
    ~Source();
    bool any = false;
    bool gone = false;  // nothing more comes; what it has is still taken
    int64_t from = 0;   // the sample that `sound` begins with
    std::vector<float> sound;
    int64_t to() const { return from + static_cast<int64_t>(sound.size()) / kRecordingSoundChannels; }
  };
  int64_t SampleAt(base::TimeTicks at) const;

  const base::TimeTicks origin_;
  base::Lock lock_;
  std::map<int, Source> sources_;
  std::optional<int64_t> next_;  // what Take() gives next; nothing before the beginning
  std::deque<std::pair<int64_t, std::optional<int64_t>>> pauses_;  // the last one may still be open
};

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_MIX_H_
