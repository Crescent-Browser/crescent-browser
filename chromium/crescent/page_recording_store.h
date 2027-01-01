// Copyright 2026 Crescent Authors. MIT License.
// Where page recordings are kept: one folder each, in a folder of Crescent's own in the data folder. Nothing here opens a path that a script or a page names.
//
//   <data folder>/Page Recordings/r0123456789abcdef/
//     film.mp4         what was filmed: clean, no cursor, no zoom
//     events.jsonl     what was done and when, one object a line; never what was typed, and no address
//     recording.json   the state ("recording", "done", "unfinished") and the receipt
//
// The list and the state are written as the film goes. A folder that still says "recording" when Crescent starts is one that was cut off: its film is looked at, and it becomes "unfinished" if
// it plays. Everything here blocks; one sequence uses it.
#ifndef CRESCENT_PAGE_RECORDING_STORE_H_
#define CRESCENT_PAGE_RECORDING_STORE_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/time/time.h"
#include "base/values.h"
#include "crescent/page_recording_film.h"

namespace crescent {

struct StoredRecording {
  StoredRecording();
  StoredRecording(StoredRecording&&);
  StoredRecording& operator=(StoredRecording&&);
  ~StoredRecording();

  std::string id;
  std::string state;
  base::Time started;
  base::Time since;  // when it came to this state
  base::FilePath folder;
  base::DictValue receipt;
};

class PageRecordingStore {
 public:
  using LookAtFilm = base::RepeatingCallback<std::optional<RecordingFilmFacts>(const base::FilePath&)>;

  explicit PageRecordingStore(base::FilePath folder);
  ~PageRecordingStore();

  // A new folder for `id`, which must not be there yet, with its state. Empty when it cannot be made.
  base::FilePath Make(std::string_view id, base::Time started);
  base::FilePath FolderOf(std::string_view id) const;  // empty for what is no id
  bool AddEvents(std::string_view id, std::string_view lines);
  // The film is closed. Written whole or not at all.
  bool Finish(std::string_view id, base::Time started, base::Time now, base::DictValue receipt);
  bool Remove(std::string_view id);
  // Newest first. A folder that is no recording is not listed and not touched.
  std::vector<StoredRecording> List() const;
  // Once, before the first recording of a run: what was cut off is kept if it plays, and what has been finished for longer than kRecordingKept goes. Answers with the ids that became "unfinished".
  std::vector<std::string> Recover(base::Time now, const LookAtFilm& look);
  // Of the disk the folder is on; -1 when that is not known.
  int64_t FreeBytes() const;

 private:
  bool WriteState(const base::FilePath& folder, std::string_view id, std::string_view state, base::Time started, base::Time since, base::DictValue receipt);
  std::optional<StoredRecording> Read(const base::FilePath& folder) const;

  const base::FilePath folder_;
};

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_STORE_H_
