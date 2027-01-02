// Copyright 2026 Crescent Authors. MIT License.
// The rules of a page recording that need no browser: its states, its clock, its limits, and when a tool's press may go on (docs/plans/v0.2/page-recording.md).
#ifndef CRESCENT_PAGE_RECORDING_POLICY_H_
#define CRESCENT_PAGE_RECORDING_POLICY_H_

#include <stdint.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

#include "base/time/time.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"

namespace crescent {

// kStarting lasts until the first picture is in the film, kFinishing until the file was opened again and looked at.
enum class RecordingState { kIdle, kStarting, kRecording, kPaused, kFinishing };

// Why a recording ended. The names are in the receipt and in the files, so they stay.
enum class RecordingEnd { kRequested, kLongest, kPausedTooLong, kDiskLow, kWindowClosed, kEncoderFailed, kNoPicture, kStoppedWorking };

constexpr std::string_view RecordingStateName(RecordingState state) {
  switch (state) {
    case RecordingState::kIdle: return "idle";
    case RecordingState::kStarting: return "starting";
    case RecordingState::kRecording: return "recording";
    case RecordingState::kPaused: return "paused";
    case RecordingState::kFinishing: return "finishing";
  }
}

constexpr std::string_view RecordingEndName(RecordingEnd end) {
  switch (end) {
    case RecordingEnd::kRequested: return "requested";
    case RecordingEnd::kLongest: return "max_length";
    case RecordingEnd::kPausedTooLong: return "paused_too_long";
    case RecordingEnd::kDiskLow: return "disk_low";
    case RecordingEnd::kWindowClosed: return "window_closed";
    case RecordingEnd::kEncoderFailed: return "encoder_failed";
    case RecordingEnd::kNoPicture: return "no_picture";
    case RecordingEnd::kStoppedWorking: return "crescent_stopped";
  }
}

inline constexpr base::TimeDelta kRecordingUsualLongest = base::Minutes(10);
inline constexpr base::TimeDelta kRecordingLongest = base::Minutes(60);
inline constexpr base::TimeDelta kRecordingLongestPause = base::Minutes(60);
// How long the first picture may take.
inline constexpr base::TimeDelta kRecordingFirstPicture = base::Seconds(5);
// A finished recording nobody collected is deleted after this.
inline constexpr base::TimeDelta kRecordingKept = base::Days(7);
// An hour of a busy page is well under the first. Below the second a running film ends while it can still be closed properly.
inline constexpr int64_t kRecordingDiskToStart = int64_t{2} << 30;
inline constexpr int64_t kRecordingDiskToGoOn = int64_t{1} << 29;
// Longer names of marks are cut.
inline constexpr size_t kRecordingMarkName = 200;
inline constexpr size_t kRecordingMarks = 1000;

// Zero or less asks for the usual length.
inline base::TimeDelta RecordingLongestFor(base::TimeDelta asked) {
  if (!asked.is_positive()) return kRecordingUsualLongest;
  return std::clamp(asked, base::Seconds(1), kRecordingLongest);
}

// Time in the film: runs from the first picture and stands still while paused, so a pause leaves no gap.
class RecordingClock {
 public:
  void Start(base::TimeTicks at) {
    started_ = at;
    paused_ = base::TimeTicks();
    left_out_ = base::TimeDelta();
  }
  bool started() const { return !started_.is_null(); }
  bool paused() const { return !paused_.is_null(); }
  // Pausing twice, or going on twice, changes nothing.
  void Pause(base::TimeTicks at) {
    if (started() && !paused()) paused_ = std::max(at, started_);
  }
  void Resume(base::TimeTicks at) {
    if (!paused()) return;
    left_out_ += std::max(at - paused_, base::TimeDelta());
    paused_ = base::TimeTicks();
  }
  // Never below zero: a picture or an event from before the start, or from a pause, counts as the moment the film stood at.
  base::TimeDelta At(base::TimeTicks at) const {
    if (!started()) return base::TimeDelta();
    if (paused() && at > paused_) at = paused_;
    return std::max(at - started_ - left_out_, base::TimeDelta());
  }
  base::TimeDelta Paused(base::TimeTicks now) const { return left_out_ + (paused() ? std::max(now - paused_, base::TimeDelta()) : base::TimeDelta()); }
  base::TimeDelta ThisPause(base::TimeTicks now) const { return paused() ? std::max(now - paused_, base::TimeDelta()) : base::TimeDelta(); }

 private:
  base::TimeTicks started_;
  base::TimeTicks paused_;
  base::TimeDelta left_out_;
};

// A bit over one turn of a 60 Hz screen: what a page drew reaches the screen within it.
inline constexpr base::TimeDelta kRecordingToScreen = base::Milliseconds(20);
// The same for a page that looked as it did before its private fields were covered. A page that had nothing more to draw says so before its last picture is on the screen, and here a picture
// too early shows what must not be seen.
inline constexpr base::TimeDelta kRecordingCoverToScreen = base::Milliseconds(150);
// No press waits longer.
inline constexpr base::TimeDelta kRecordingLongestHold = base::Milliseconds(300);

// True when a picture shows the page as it was when it said it had drawn, at `drawn` (null: not yet). `again` is a picture the capturer sent a second time, because nothing new had reached
// the screen when it was asked: right after the page drew, that is the picture from before.
inline bool RecordingPictureShows(base::TimeTicks taken, base::TimeTicks drawn, bool again) {
  return !drawn.is_null() && taken >= drawn + (again ? kRecordingToScreen : base::TimeDelta());
}

// Whether a page that no picture may be taken of can be in a picture. It still is in those under way when it has just left the film, and for as long as the screen takes to show what came
// after it.
class RecordingBlockedPages {
 public:
  // What the film shows at `now`; asked for every picture, and often between them.
  void See(bool blocked, base::TimeTicks now) {
    if (blocked || blocked_) clear_from_ = now + kRecordingCoverToScreen;
    blocked_ = blocked;
  }
  bool MayShow(base::TimeTicks taken) const { return blocked_ || taken < clear_from_; }

 private:
  bool blocked_ = false;
  base::TimeTicks clear_from_;
};

// How long the film stands still when the pages of a window take another place in it: a picture taken before that would be cut where they are not yet.
inline constexpr base::TimeDelta kRecordingSettles = base::Milliseconds(100);

// Where `part` of a filmed area is in a picture of it that fills `content`. Even numbers, as a film's colours need, and never more than the part.
inline gfx::Rect RecordingPartInPicture(const gfx::Rect& part, const gfx::Size& area, const gfx::Rect& content) {
  if (area.IsEmpty()) return gfx::Rect();
  const double x = double{1} * content.width() / area.width(), y = double{1} * content.height() / area.height();
  const auto up = [](double at) { return static_cast<int>(std::ceil(at / 2 - 0.01)) * 2; };
  const auto down = [](double at) { return static_cast<int>(std::floor(at / 2 + 0.01)) * 2; };
  const int left = up(content.x() + part.x() * x), top = up(content.y() + part.y() * y);
  return gfx::Rect(left, top, std::max(0, down(content.x() + part.right() * x) - left), std::max(0, down(content.y() + part.bottom() * y) - top));
}

// `part`, as large as it fits, in the middle of `size`.
inline gfx::RectF RecordingFitIn(const gfx::Size& part, const gfx::Size& size) {
  if (part.IsEmpty() || size.IsEmpty()) return gfx::RectF();
  const float larger = std::min(float{1} * size.width() / part.width(), float{1} * size.height() / part.height());
  const float w = part.width() * larger, h = part.height() * larger;
  return gfx::RectF((size.width() - w) / 2, (size.height() - h) / 2, w, h);
}

// "r" and 16 lower-case hex digits, and nothing else: an id becomes the name of a folder.
inline bool IsRecordingId(std::string_view id) {
  return id.size() == 17 && id[0] == 'r' &&
         std::ranges::all_of(id.substr(1), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_POLICY_H_
