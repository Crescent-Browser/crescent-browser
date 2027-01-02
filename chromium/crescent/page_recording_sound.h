// Copyright 2026 Crescent Authors. MIT License.
// The sound of a page recording: what the pages in the film play, and the person's microphone when they want it, mixed into one file beside the film. In a file of its own, because a still page
// sends no pictures for a long time and a writer of both would make the sound wait for them. The finished video has both (page_recording_finish.h).
//
// The pages' sound is the tab's own: nothing else the computer plays is in it, and the person goes on hearing it.
#ifndef CRESCENT_PAGE_RECORDING_SOUND_H_
#define CRESCENT_PAGE_RECORDING_SOUND_H_

#include <map>
#include <memory>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "crescent/page_recording_mix.h"

namespace content {
class WebContents;
}

namespace crescent {

// UI thread.
class RecordingSound {
 public:
  explicit RecordingSound(base::FilePath file);
  RecordingSound(const RecordingSound&) = delete;
  RecordingSound& operator=(const RecordingSound&) = delete;
  ~RecordingSound();

  // May be asked at any time, also while it runs.
  void Listen(bool pages, bool microphone);
  // The pages in the film now that may be heard.
  void SetPages(const std::vector<content::WebContents*>& pages);

  // The film's time zero. Nothing is kept of what was heard before.
  void Begin(base::TimeTicks at);
  // Nothing listens while it is paused, whatever is asked of it meanwhile.
  void Pause(base::TimeTicks at);
  void Resume(base::TimeTicks at);
  // Ends it. `done` says whether anything was heard; if not, or without Begin, there is no file. Once.
  void End(base::TimeTicks at, base::OnceCallback<void(bool heard)> done);

 private:
  class Input;
  class Writer;

  void OpenPage(content::WebContents* page);
  void OpenMicrophone();
  void Pump();
  void Close(base::TimeTicks at, base::OnceCallback<void(bool)> done);

  const scoped_refptr<base::SequencedTaskRunner> files_;
  const scoped_refptr<RecordingMix> mix_;
  std::unique_ptr<Writer, base::OnTaskRunnerDeleter> writer_;
  void StopListening();
  bool pages_wanted_ = false;
  bool microphone_wanted_ = false;
  bool paused_ = false;
  bool begun_ = false;
  bool ended_ = false;
  int next_source_ = 1;
  std::map<base::UnguessableToken, std::unique_ptr<Input>> pages_;  // by the group of a page's streams
  std::unique_ptr<Input> microphone_;
  base::RepeatingTimer pump_;
  base::OneShotTimer quiet_;
  base::WeakPtrFactory<RecordingSound> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDING_SOUND_H_
