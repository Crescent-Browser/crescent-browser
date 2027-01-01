// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recording_mix.h"

#include <algorithm>
#include <cmath>

namespace crescent {
namespace {

// Two pieces that miss each other by less than this belong together.
constexpr int64_t kSeam = kRecordingSoundRate / 20;
// A sound card's clock is not the computer's. What has drifted this far is led back by one sample a piece, which nobody hears: left alone, it would come to a gap or a cut.
constexpr int64_t kDrifted = kRecordingSoundRate / 200;
// No source has more waiting: what nobody takes goes, the oldest first.
constexpr int64_t kLongestWait = 6 * kRecordingSoundRate;

// Two loud sources together are more than a file can hold. Above this the sound is pressed together instead of cut.
constexpr float kLoud = 0.8f;
float Within(float x) {
  const float size = std::abs(x);
  if (size <= kLoud) return x;
  return std::copysign(kLoud + (1 - kLoud) * std::tanh((size - kLoud) / (1 - kLoud)), x);
}

}  // namespace

RecordingMix::Source::Source() = default;
RecordingMix::Source::~Source() = default;

RecordingMix::RecordingMix(base::TimeTicks now) : origin_(now) {}
RecordingMix::~RecordingMix() = default;

int64_t RecordingMix::SampleAt(base::TimeTicks at) const { return std::llround((at - origin_).InSecondsF() * kRecordingSoundRate); }

void RecordingMix::Add(int source, base::TimeTicks at, base::span<const float> sound) {
  base::AutoLock locked(lock_);
  Source& to = sources_[source];
  int64_t from = SampleAt(at);
  int64_t length = static_cast<int64_t>(sound.size()) / kRecordingSoundChannels;
  bool one_more = false;
  if (to.sound.empty()) {
    // All of it was taken, or this is the first: it goes on where it was unless there was a break.
    if (!to.any || std::abs(from - to.from) > kSeam) to.from = from;
    from = to.from;
    to.any = true;
  }
  if (const int64_t off = from - to.to(); std::abs(off) <= kSeam) {
    from = to.to();
    one_more = off > kDrifted && length > 1;
    if (off < -kDrifted && length > 1) --length;
  }
  if (from + length <= to.to()) return;
  if (from > to.to()) {
    if (from - to.to() > kLongestWait) {
      to.sound.clear();
      to.from = from;
    } else {
      to.sound.resize((from - to.from) * kRecordingSoundChannels, 0.f);
    }
  }
  const size_t skip = static_cast<size_t>(to.to() - from) * kRecordingSoundChannels;
  const base::span<const float> fresh = sound.subspan(skip, static_cast<size_t>(length) * kRecordingSoundChannels - skip);
  to.sound.insert(to.sound.end(), fresh.begin(), fresh.end());
  if (one_more) to.sound.insert(to.sound.end(), {fresh[fresh.size() - 2], fresh[fresh.size() - 1]});
  if (const int64_t over = to.to() - to.from - kLongestWait; over > 0) {
    to.sound.erase(to.sound.begin(), to.sound.begin() + over * kRecordingSoundChannels);
    to.from += over;
  }
}

void RecordingMix::Forget(int source) {
  base::AutoLock locked(lock_);
  if (auto found = sources_.find(source); found != sources_.end()) found->second.gone = true;
}

void RecordingMix::Begin(base::TimeTicks at) {
  base::AutoLock locked(lock_);
  if (!next_) next_ = SampleAt(at);
}

void RecordingMix::Pause(base::TimeTicks at) {
  base::AutoLock locked(lock_);
  if (!next_ || (!pauses_.empty() && !pauses_.back().second)) return;
  pauses_.emplace_back(std::max(SampleAt(at), *next_), std::nullopt);
}

void RecordingMix::Resume(base::TimeTicks at) {
  base::AutoLock locked(lock_);
  if (pauses_.empty() || pauses_.back().second) return;
  pauses_.back().second = std::max(SampleAt(at), pauses_.back().first);
}

std::vector<float> RecordingMix::Take(base::TimeTicks until) {
  base::AutoLock locked(lock_);
  std::vector<float> mixed;
  if (!next_) return mixed;
  const int64_t last = SampleAt(until);
  while (*next_ < last) {
    int64_t end = last;
    if (!pauses_.empty()) {
      const auto [from, to] = pauses_.front();
      if (*next_ >= from) {
        if (!to) break;
        next_ = std::max(*next_, *to);
        pauses_.pop_front();
        continue;
      }
      end = std::min(end, from);
    }
    const size_t at = mixed.size();
    mixed.resize(at + static_cast<size_t>(end - *next_) * kRecordingSoundChannels, 0.f);
    const base::span<float> out = base::span(mixed).subspan(at);
    for (const auto& [id, source] : sources_) {
      const int64_t from = std::max(*next_, source.from), to = std::min(end, source.to());
      if (from >= to) continue;
      const size_t count = static_cast<size_t>(to - from) * kRecordingSoundChannels;
      const auto have = base::span(source.sound).subspan(static_cast<size_t>(from - source.from) * kRecordingSoundChannels, count);
      const auto put = out.subspan(static_cast<size_t>(from - *next_) * kRecordingSoundChannels, count);
      for (size_t i = 0; i < count; ++i) put[i] += have[i];
    }
    for (float& one : out) one = Within(one);
    next_ = end;
  }
  for (auto& [id, source] : sources_) {
    const int64_t used = std::clamp<int64_t>(*next_ - source.from, 0, source.to() - source.from);
    source.sound.erase(source.sound.begin(), source.sound.begin() + used * kRecordingSoundChannels);
    source.from += used;
  }
  std::erase_if(sources_, [](const auto& one) { return one.second.gone && one.second.sound.empty(); });
  return mixed;
}

}  // namespace crescent
