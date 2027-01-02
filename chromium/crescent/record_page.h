// Copyright 2026 Crescent Authors. MIT License.
// Recording by hand (docs/plans/v0.2/page-recording.md): the command "Record Page", what shows that a recording runs, whoever started it, and the video that is saved afterwards.
//
// The film is the page area of the window. When it ends, by itself too, the video is made and saved in the Downloads folder. macOS only so far; elsewhere the command does not run.
// UI thread. Compiled into the browser (patch 0031).
#ifndef CRESCENT_RECORD_PAGE_H_
#define CRESCENT_RECORD_PAGE_H_

#include <memory>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback_forward.h"
#include "base/time/time.h"

class BrowserWindowInterface;

namespace ui {
class SimpleMenuModel;
}

namespace crescent {

// The command. While anything is being recorded it ends that, in any window; otherwise it shows this window as it will look in the video (record_setup_card.h), and starts when it is run again. Not
// in a private window.
bool CanRecordPage(BrowserWindowInterface* browser);
void ToggleRecordPage(BrowserWindowInterface* browser);
// "Record Page", or "Stop Recording".
std::u16string RecordPageCommandName();

struct RecordPageState {
  bool by_script = false;
  bool paused = false;
  base::TimeDelta length;
  std::optional<int> making;  // the film has ended and the person's video is being made, in percent
  bool saved = false;         // the person's video is saved, and can still be given another look
};
// What is shown in the sidebar, and in the menu bar until the video is saved. Nothing when nothing is recorded.
std::optional<RecordPageState> GetRecordPageState();
// "Recording 1:05", "Paused 1:05", "A script is recording 1:05", "Making the video 40%", "Recording saved".
std::u16string RecordPageWords(const RecordPageState& state);
// Runs when that changes, each second while it runs.
base::CallbackListSubscription AddRecordPageChanged(base::RepeatingClosure changed);
// Stop, and for the person's own: pause, delete, the background and the frame, the sounds. Of a saved one: where it is, and another look.
std::unique_ptr<ui::SimpleMenuModel> CreateRecordPageMenu();
void StopRecordingPage();
// The saved one is no longer shown.
void DismissSavedRecording();

// With the service it uses (page_recording_service.h).
void StartRecordPageForBrowser();
void StopRecordPageForBrowser();

}  // namespace crescent

#endif  // CRESCENT_RECORD_PAGE_H_
