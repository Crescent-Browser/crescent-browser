// Copyright 2026 Crescent Authors. MIT License.
// How a finished video is made of a film and the list of what was done (docs/plans/v0.2/page-recording.md): which moment of the film shows when, where the cursor is, what the view is on, and
// when a caption shows. Only numbers: page_recording_finish.h draws.
//
// A tool presses without moving a pointer, and faster than an eye follows. So the cursor's way is made up, and the film is held still where there is no time for it. A person moved the pointer
// and had the time: their way is taken as it was, and nothing is held.
#ifndef CRESCENT_PAGE_RECORDING_EDIT_H_
#define CRESCENT_PAGE_RECORDING_EDIT_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size_f.h"

namespace crescent {

struct RecordingEvent {
  enum class Kind { kDown, kUp, kMove, kWheel, kPress, kKey, kMark };
  Kind kind = Kind::kMove;
  double t = 0;  // in the film, in seconds
  gfx::PointF at;
  std::optional<gfx::RectF> box;  // of what was pressed, when that is known
  std::string name;               // of a mark
  bool person = false;
};
// The lines of events.jsonl. What does not read, or is of no use here, is left out.
std::vector<RecordingEvent> ReadRecordingEvents(std::string_view lines);

struct RecordingEditOptions {
  bool cursor = true;
  bool clicks = true;    // a ring where something is pressed
  bool zoom = true;
  bool captions = true;  // a mark's name
  // Leaves out the time in which nothing is done. Not said: for a tool, whose waits say nothing; not for a person, who may be explaining.
  std::optional<bool> cut_waits;
  // The last picture stays a moment while the camera goes back to see all of it. For a frame and a background: close up they are out of sight.
  bool ends_wide = false;
};

inline constexpr double kRecordingFinishedRate = 60;
// No finished video is longer, whatever the film says of itself.
inline constexpr double kRecordingFinishedLongest = 3 * 3600;

class RecordingEdit {
 public:
  struct Caption {
    double from, to;
    std::string text;
  };
  // What a quick drag carries, drawn along with the cursor: the page moved it too fast to see.
  struct Carried {
    gfx::RectF box;
    gfx::Vector2dF by;
  };
  struct Press {
    double at;
    gfx::PointF where;  // in the film
  };
  // What changed in the film between two moments; empty when nothing did or nobody knows.
  using Changed = base::RepeatingCallback<gfx::RectF(double before, double after)>;

  RecordingEdit(std::vector<RecordingEvent> events, const gfx::SizeF& size, double length, const RecordingEditOptions& options);
  ~RecordingEdit();

  // The moments Plan() may ask about.
  std::vector<double> MomentsToCompare() const;
  // Once, before all that follows. Times are those of the finished video, in seconds.
  void Plan(const Changed& changed);

  double length() const { return length_out_; }
  int pictures() const { return static_cast<int>(views_.size()); }
  double FilmTime(double at) const;
  // The stretches in which the film runs, in order: what belongs to it, its sound, goes where they are. Between them it stands still, or something was left out.
  struct Stretch {
    double from, length;  // in the film
    double out;           // where it begins in the video
  };
  std::vector<Stretch> Stretches() const;
  std::optional<gfx::PointF> CursorAt(double at) const;
  std::optional<Carried> CarriedAt(double at) const;
  // The part of the film that fills the picture. By number, as each view comes from the one before.
  const gfx::RectF& View(int picture) const { return views_[picture]; }
  const std::vector<Press>& presses() const { return presses_; }
  const std::vector<Caption>& captions() const { return captions_; }
  int zooms() const { return static_cast<int>(shots_.size()); }

 private:
  struct Act;
  struct Piece {
    double from, length, out;
    bool hold;
    int drag = -1;
  };
  struct Hop {
    double from, to;
    gfx::PointF a, b;
  };
  struct Shot {
    double from, to;
    gfx::RectF box;
    double last;  // the end of what was done, in the film
  };

  void FindActs();
  void PlanTime();
  void PlanShots(const Changed& changed);
  void PlanViews();
  double OutOf(double t) const;
  const Piece& PieceAt(double at) const;
  gfx::RectF Around(const gfx::RectF& box) const;

  const std::vector<RecordingEvent> events_;
  const gfx::SizeF size_;
  const double length_;
  const RecordingEditOptions options_;
  const double big_;  // what is drawn keeps its size, whatever the density of the screen
  bool by_hand_ = false;
  std::vector<Act> acts_;
  std::vector<Piece> pieces_;
  std::vector<Hop> hops_;
  std::vector<Shot> shots_;
  std::vector<std::pair<double, gfx::PointF>> hand_;
  std::vector<Press> presses_;
  std::vector<std::pair<double, int>> drags_;  // when one begins in the video, and which
  std::vector<Caption> captions_;
  std::vector<gfx::RectF> views_;
  double length_out_ = 0;
  double close_until_ = 0;  // no zoom after this
};

// Slow at both ends. 0 to 1.
double RecordingEase(double x);

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_EDIT_H_
