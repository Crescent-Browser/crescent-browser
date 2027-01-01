// Copyright 2026 Crescent Authors. MIT License.
// Where page recordings are kept: one folder each, in a folder of Crescent's own in the data folder. Nothing here opens a path that a script or a page names.
//
//   <data folder>/Page Recordings/r0123456789abcdef/
//     film.mp4         what was filmed: clean, no cursor, no zoom
//     events.jsonl     what was done and when, one object a line; never what was typed, and no address
//     finished.mp4     the video made of them, when one was asked for; finished.mp4.making.mp4 while it is made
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

  // Whether it is this one's. Everybody's are, when nobody is named.
  bool Of(std::string_view owner) const;
};

class PageRecordingStore {
 public:
  using LookAtFilm = base::RepeatingCallback<std::optional<RecordingFilmFacts>(const base::FilePath&)>;

  explicit PageRecordingStore(base::FilePath folder);
  ~PageRecordingStore();

  // A new folder for `id`, which must not be there yet, with its state and who it belongs to. Empty when it cannot be made.
  base::FilePath Make(std::string_view id, base::Time started, std::string_view by = {});
  base::FilePath FolderOf(std::string_view id) const;  // empty for what is no id
  bool AddEvents(std::string_view id, std::string_view lines);
  // The film is closed. The state is the receipt's own, or "done". Written whole or not at all.
  bool Finish(std::string_view id, base::Time started, base::Time now, base::DictValue receipt);
  // One recording; nothing when there is none by this id. Empty: the newest that ended. Only one of `by`'s, unless that is empty.
  std::optional<StoredRecording> Find(std::string_view id, std::string_view by = {}) const;
  // Notes the finished video in the receipt, as "finished".
  bool NoteFinished(std::string_view id, base::DictValue finished);
  // Adds to the receipt.
  bool Note(std::string_view id, base::DictValue more);
  bool Remove(std::string_view id);
  // Newest first. A folder that is no recording is not listed and not touched.
  std::vector<StoredRecording> List() const;
  // What was cut off becomes "unfinished", also when it does not open: only what has nothing in it goes. What ended longer than kRecordingKept ago goes too. `running` is left alone, and the one a video is made of (`finishing`) is not deleted.
  // Answers with the ids that became "unfinished".
  std::vector<std::string> Recover(base::Time now, const LookAtFilm& look, std::string_view running = {}, std::string_view finishing = {});
  // Of the disk the folder is on; -1 when that is not known.
  int64_t FreeBytes() const;

 private:
  bool WriteState(const base::FilePath& folder, std::string_view id, std::string_view state, base::Time started, base::Time since, base::DictValue receipt);
  std::optional<StoredRecording> Read(const base::FilePath& folder) const;

  const base::FilePath folder_;
};

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_STORE_H_
