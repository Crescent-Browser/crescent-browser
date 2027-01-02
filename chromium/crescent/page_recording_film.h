// Copyright 2026 Crescent Authors. MIT License.
// The film of a page recording: one hardware H.264 encoder and one MP4, written in pieces as it goes, so that what is on disk plays even if Crescent stops. macOS only so far.
#ifndef CRESCENT_PAGE_RECORDING_FILM_H_
#define CRESCENT_PAGE_RECORDING_FILM_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/time/time.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"

namespace gfx {
struct GpuMemoryBufferHandle;
}

namespace crescent {

class RecordingFilm {
 public:
  virtual ~RecordingFilm() = default;

  // Null, with why in `problem`, when there is no such encoder or the file cannot be made. Nothing may be at `path`.
  static std::unique_ptr<RecordingFilm> Open(const base::FilePath& path, const gfx::Size& size, std::string& problem);

  enum class Added { kYes, kNoRoom, kFailed };
  // One picture, on screen from `at` until the next one's own time, however long that is. The surface it was drawn into goes to the encoder as it is, and `done` runs when the encoder has let
  // go of it, also when the picture was not taken. kNoRoom: the encoder is behind, or the time did not move.
  // `part`: only that much of the picture is in the film, as large as it fits, and is copied for it unless it is all of a picture of the film's size. Empty: all of it.
  virtual Added Add(const gfx::GpuMemoryBufferHandle& picture, const gfx::Rect& part, base::TimeDelta at, base::OnceClosure done) = 0;
  // Ends the film at `end` and closes the file. Called once; `closed` runs on this sequence, with false when the writer says it failed.
  virtual void Close(base::TimeDelta end, base::OnceCallback<void(bool)> closed) = 0;
  virtual const std::string& problem() const = 0;
};

// A file of sound beside the film (page_recording_sound.h): AAC, written in pieces too. Sound is as RecordingMix gives it. Blocks; any one sequence.
class RecordingSoundFile {
 public:
  virtual ~RecordingSoundFile() = default;
  // Null when the file cannot be made. Nothing may be at `path`.
  static std::unique_ptr<RecordingSoundFile> Open(const base::FilePath& path);
  // One after another from the beginning of the film, silence too: a file whose first sound comes later begins with that sound.
  virtual bool Add(base::span<const float> sound) = 0;
  // False when what was written cannot be used.
  virtual bool Close() = 0;
};

// What is in a film's file, read back from the disk.
struct RecordingFilmFacts {
  base::TimeDelta length;
  int64_t bytes = 0;
  int pictures = 0;
  gfx::Size size;
};
// Nothing when the file does not open, or its first picture does not decode. Blocks.
std::optional<RecordingFilmFacts> ReadRecordingFilm(const base::FilePath& path);
// The same without going through the whole film: `pictures` stays 0. For a film that was cut off, whose end may be in pieces.
std::optional<RecordingFilmFacts> LookAtRecordingFilm(const base::FilePath& path);

// The surface a picture is in, to tell a picture that was sent again from a new one. 0: in none.
uint32_t RecordingPictureSurface(const gfx::GpuMemoryBufferHandle& picture);

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_FILM_H_
