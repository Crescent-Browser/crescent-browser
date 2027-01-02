// Copyright 2026 Crescent Authors. MIT License.
// Draws the finished video of a recording: the film with a cursor, rings where something is pressed, zoom and captions, and around it a window on a background when that is asked for. The
// film stays as it is, so a video can be made again another way. macOS only so far.
#ifndef CRESCENT_PAGE_RECORDING_FINISH_H_
#define CRESCENT_PAGE_RECORDING_FINISH_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/time/time.h"
#include "crescent/desktop_picture.h"
#include "crescent/page_recording_edit.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/geometry/size.h"

namespace crescent {

// Those that Crescent brings are drawn here and are no pictures: nobody else's picture goes into a person's video unasked. kDesktop and kPicture are for what the person chose themselves.
enum class RecordingBackground { kNone, kDawn, kDusk, kNight, kPaper, kDesktop, kPicture };
std::optional<RecordingBackground> RecordingBackgroundFrom(std::string_view name);  // "none", "dawn", "dusk", "night", "paper", "desktop", "picture"
std::string_view RecordingBackgroundName(RecordingBackground background);

// How much of the background is seen around the window.
enum class RecordingMargin { kNarrow, kMedium, kWide };
std::optional<RecordingMargin> RecordingMarginFrom(std::string_view name);  // "narrow", "medium", "wide"
std::string_view RecordingMarginName(RecordingMargin margin);

struct RecordingLook {
  // kNone: the film fills the picture, which keeps its shape. Any other: the film is a window on it, in a wide picture.
  RecordingBackground background = RecordingBackground::kNone;
  RecordingMargin margin = RecordingMargin::kMedium;
  // A title bar over the window.
  bool bar = true;
  DesktopPictureAsk desktop;  // for kDesktop
  base::FilePath picture;     // for kPicture
  std::string title;  // in the bar. Nothing is written there unasked: an address may be private
  bool operator==(const RecordingLook&) const = default;
};

struct RecordingFinishRequest {
  base::FilePath film;
  base::FilePath list;
  base::FilePath sound;  // of the film, if there is a file there; it goes along with the film where that runs
  base::FilePath to;  // replaced when it is there
  RecordingEditOptions edit;
  RecordingLook look;
};

struct RecordingFinished {
  std::string problem;  // empty when it is made
  base::TimeDelta length;
  int64_t bytes = 0;
  gfx::Size size;
  int zooms = 0;
  int presses = 0;
  int captions = 0;
  bool sound = false;
  // What was drawn. kDusk in place of a picture that could not be read.
  RecordingBackground background = RecordingBackground::kNone;
};

// Blocks, for about an eighth of the video's length, longer when the film is large. `go_on` hears how far it is, 0 to 1, and ends the work with false: "cancelled". What was there before then
// stays. "disk_low" when the disk fills up meanwhile.
RecordingFinished FinishRecording(const RecordingFinishRequest& request, const base::RepeatingCallback<bool(double)>& go_on);

// Shows a look on a picture of the page, before anything is filmed. What it shows is laid out and drawn by the same code as the video. On one sequence; blocks.
class RecordingPreview {
 public:
  RecordingPreview();
  RecordingPreview(const RecordingPreview&) = delete;
  RecordingPreview& operator=(const RecordingPreview&) = delete;
  ~RecordingPreview();

  // `film`: how large the film would be, in pixels; `page` may be smaller. The answer is `width` wide and has the shape of the video. Nothing when it cannot be drawn.
  SkBitmap Draw(const RecordingLook& look, const SkBitmap& page, const gfx::Size& film, int width);

 private:
  struct Under;
  std::unique_ptr<Under> under_;
};
// A background alone. Nothing when its picture cannot be read. Blocks.
SkBitmap RecordingSwatch(const RecordingLook& look, const gfx::Size& size);

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_FINISH_H_
