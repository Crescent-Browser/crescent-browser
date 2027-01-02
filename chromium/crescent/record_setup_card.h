// Copyright 2026 Crescent Authors. MIT License.
// What "Record Page" shows before anything is filmed (crescent/record_page.h): the page as it will look in the video, with the background, the margin around it, the title bar and the sounds to
// choose. macOS only so far, as the recorder is. UI thread. Compiled into the browser (patch 0031).
#ifndef CRESCENT_RECORD_SETUP_CARD_H_
#define CRESCENT_RECORD_SETUP_CARD_H_

#include "base/functional/callback.h"
#include "crescent/page_recording_finish.h"

class BrowserWindowInterface;

namespace crescent {

// What the card asks of Record Page. The choices themselves are the prefs of record_page_prefs.h; the card shows them as they are, whoever changes them.
struct RecordSetup {
  RecordSetup();
  RecordSetup(RecordSetup&&);
  RecordSetup& operator=(RecordSetup&&);
  ~RecordSetup();

  base::RepeatingCallback<RecordingLook(BrowserWindowInterface*)> look;
  base::RepeatingCallback<bool()> microphone_on;
  base::RepeatingClosure toggle_microphone;  // may ask the person first
  base::RepeatingClosure choose_picture;
  base::RepeatingCallback<void(BrowserWindowInterface*)> start;
};

// There is one at a time: one in another window goes.
void ShowRecordSetupCard(BrowserWindowInterface* browser, RecordSetup setup);
// Whether `browser` shows it; then the recording starts, as with its button.
bool StartFromRecordSetupCard(BrowserWindowInterface* browser);
void CloseRecordSetupCard();

}  // namespace crescent

#endif  // CRESCENT_RECORD_SETUP_CARD_H_
