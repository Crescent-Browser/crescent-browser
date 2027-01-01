// Copyright 2026 Crescent Authors. MIT License.
// The browser's one recorder (page_recorder.h), for everybody who records: a script (the `record` verbs of the control channel), and the person. Each recording has an owner. A person may stop
// any of them. A script gets to those that scripts started and to no other: it does not learn what the person recorded.
//
// Who starts one has asked the person before. macOS only so far; UI thread.
#ifndef CRESCENT_PAGE_RECORDING_SERVICE_H_
#define CRESCENT_PAGE_RECORDING_SERVICE_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "crescent/page_recorder.h"

namespace crescent {

class PageRecordingService {
 public:
  using Reply = PageRecorder::Reply;
  enum class Owner { kPerson, kScript };
  struct Video {
    RecordingEditOptions edit;
    RecordingLook look;
  };
  struct Running {
    Owner owner = Owner::kPerson;
    bool starting = false;
    bool paused = false;
    bool ending = false;  // the film is being closed
    base::TimeDelta length;
  };

  // `folder` is where recordings are kept.
  explicit PageRecordingService(base::FilePath folder);
  PageRecordingService(const PageRecordingService&) = delete;
  PageRecordingService& operator=(const PageRecordingService&) = delete;
  ~PageRecordingService();

  // The browser's, from its start to its end; null before, after, and where pages are not recorded.
  static PageRecordingService* Get();
  static void StartForBrowser(const base::FilePath& user_data_dir);
  static void StopForBrowser();

  // As PageRecorder has them. To a script a recording of the person's is not there: "no_recording", and "idle" in the status. Only Start says that one runs.
  void Start(Owner who, RecordingOptions options, Reply reply);
  base::DictValue Pause(Owner who);
  base::DictValue Resume(Owner who);
  base::DictValue Mark(Owner who, const std::string& name);
  void Cancel(Owner who, Reply reply);
  void Restart(Owner who, Reply reply);
  base::DictValue Status(Owner who) const;
  void List(Owner who, Reply reply);
  // The receipt, and with `video` also "finished", as Finish answers. It waits for another video that is being made. When the video fails, the receipt has "videoError" and the film is kept.
  void Stop(Owner who, std::optional<Video> video, Reply reply);
  void Finish(Owner who, const std::string& id, Video video, Reply reply);
  // The video of a receipt, as Stop() makes it.
  void MakeVideo(Video video, base::DictValue receipt, Reply reply);
  // Adds to the receipt of a recording that is kept.
  void Note(const std::string& id, base::DictValue more) { recorder_.NoteOf(id, std::move(more)); }
  // What the person's recording that runs hears from now on.
  void Listen(bool pages, bool microphone);

  // For what shows it. `changed` runs when a recording starts, pauses, goes on and ends.
  std::optional<Running> running() const;
  // How much of this recording's video is made, from 0 to 1.
  double made(const std::string& id) const;
  base::CallbackListSubscription AddChanged(base::RepeatingClosure changed);

 private:
  static std::string NameOf(Owner who);
  // Whether `who` may touch the recording that runs, or else the one that ran last.
  bool MayTouch(Owner who) const { return who == Owner::kPerson || recorder_.by() == NameOf(who); }
  void Stopped(std::optional<Video> video, Reply reply, base::DictValue receipt);
  void MakeNow(Video video, Reply reply, base::DictValue receipt);
  void VideoMade(Reply reply, base::DictValue receipt, base::DictValue answer);
  void Changed();

  PageRecorder recorder_;
  std::vector<base::OnceClosure> waiting_;  // videos to make once the one that is being made is done
  base::RepeatingClosureList changed_;
  base::OneShotTimer tidy_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<PageRecordingService> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_SERVICE_H_
