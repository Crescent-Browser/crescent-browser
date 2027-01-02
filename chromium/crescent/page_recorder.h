// Copyright 2026 Crescent Authors. MIT License.
// The page recorder: films a page, or the page area of a window, into one file, and writes down what was done to the pages meanwhile (docs/plans/v0.2/page-recording.md).
//
// It makes the plain film and the list, and of those a finished video with cursor, zoom and more. It has no button and asks nobody for permission: what starts it has to have asked. macOS only
// so far.
//
// While it films:
// - one encoder runs on across tabs, splits and Peeks; only where the pictures come from changes;
// - what private fields hold is left out of every page's own painting, in every window, so that a page that comes into the film later was never drawn with it;
// - a press a tool makes waits until the page it acts on is in the film as the press will find it, never longer than kRecordingLongestHold.
#ifndef CRESCENT_PAGE_RECORDER_H_
#define CRESCENT_PAGE_RECORDER_H_

#include <memory>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/values.h"
#include "crescent/page_recording_finish.h"
#include "ui/gfx/geometry/rect.h"

class BrowserWindowInterface;

namespace content {
class WebContents;
}

namespace crescent {

struct RecordingOptions {
  // True: the film goes with the page a tool acts on, on screen or not. False: what the person sees in the window.
  bool follow_tool = false;
  // Both may be null: the page shown in the window used last that is no private one.
  base::WeakPtr<content::WebContents> page;
  base::WeakPtr<BrowserWindowInterface> window;
  base::TimeDelta longest;  // zero: the usual
  bool sound = false;        // whether there may be any in the film, now or later (Listen)
  bool pages_sound = false;
  bool microphone = false;  // who asks has seen to it that the system lets Crescent use one
  // The receipt, whatever ended it, also when it was stopped or cancelled. Not for a start that came to nothing.
  base::RepeatingCallback<void(base::DictValue)> ended;
  std::string by;           // who it belongs to, kept in the receipt: List and Finish can be asked for one owner's only
  bool cover_private_fields = true;  // only a test of the cover says false
};

// UI thread only. One recording at a time in a browser. Answers are objects with "id", "state" and more, or with "error" and nothing done.
class PageRecorder {
 public:
  using Reply = base::OnceCallback<void(base::DictValue)>;

  // Recordings go into `folder`.
  explicit PageRecorder(base::FilePath folder);
  PageRecorder(const PageRecorder&) = delete;
  PageRecorder& operator=(const PageRecorder&) = delete;
  ~PageRecorder();

  // Runs, in a task of its own, after the state changed, and when a video is done.
  void SetChanged(base::RepeatingClosure changed);

  // Answers when the first picture is in the film, which is when every page it shows has drawn without what its private fields hold. "already_recording" (with the "id" of the one that runs), "no_window", "capture_blocked" (the page may not be pictured), "disk_low", "encoder_failed", "no_picture", "cannot_write", "cancelled".
  void Start(RecordingOptions options, Reply reply);
  // Both answer with the status; asked twice, nothing changes. "no_recording".
  base::DictValue Pause();
  base::DictValue Resume();
  // What is heard from now on, in a recording that was started with `sound`.
  void Listen(bool pages, bool microphone);
  // A name for this moment. "no_recording", "too_many_marks".
  base::DictValue Mark(const std::string& name);
  // Answers with the receipt once the file was opened again and looked at. Asked again, the same receipt. "no_recording" when nothing was recorded in this run.
  void Stop(Reply reply);
  // Stops and deletes: {"state": "cancelled"}. So is a start that was not answered yet, by Stop too. "no_recording".
  void Cancel(Reply reply);
  // Ends the recording that runs and starts another like it, from where the film is now: answers as Start does, with the receipt of the first under "stopped", also when the second did not start. Both
  // together are no longer than the first might have been. "no_recording", and "no_window" when what was filmed is gone.
  void Restart(Reply reply);
  // Makes the finished video of a recording that ended; of the newest when `id` is empty. Only one of `by`'s, unless that is empty. Answers when it is there, with "id" and "finished". Asked again it is made anew, also in another look.
  // One at a time, and a recording may run meanwhile. "already_finishing" (with the "id"), "no_recording", "disk_low", "finish_failed" with the "problem", "cancelled".
  void Finish(const std::string& by, const std::string& id, RecordingEditOptions edit, RecordingLook look, Reply reply);
  // Asks that to end: {"state": "cancelling"}. What it answers is the last word, "cancelled" unless it was done already. An earlier video then stays. "no_recording" when none is being made.
  base::DictValue CancelFinish();
  base::DictValue Status() const;
  // Whose the recording is that runs, or else the last one of this run; empty when there is none.
  std::string by() const;
  // What is in the folder, newest first, also from earlier runs: {"recordings": [...]}. Only `by`'s, unless that is empty.
  void List(const std::string& by, Reply reply);
  // Adds to the receipt of one that is kept.
  void NoteOf(const std::string& id, base::DictValue more);
  // Which one a video is made of now; empty when none is.
  std::string finishing() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

// Where the pages of a window are, on the screen: what a film of that window shows. The bars that Crescent puts over them are not in it, except the one between two that are one above the other.
// Empty when no page is laid out.
gfx::Rect FilmedPartOf(BrowserWindowInterface* window);
// The pages that are on show in a window: the active tab's, those of its split, and a Peek over either, each after the one it covers.
std::vector<content::WebContents*> PagesShownIn(BrowserWindowInterface* window);

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDER_H_
