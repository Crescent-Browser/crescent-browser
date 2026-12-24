// Copyright 2026 Crescent Authors. MIT License.
// The crash note in the browser (docs/plans/v0.2/step-8.md, section 4): a dialog with one text about the last stop, and Copy, Save… and Show crash files. The text and
// what may be in it are native/core/config/crash_note.h. Nothing is sent, no program is started, and no crash file is opened: their times come from the folder.
//
// Two places open it: the second button of Chromium's bubble "Crescent didn't shut down correctly" (0027-crash-note.patch) and Settings > Advanced. The definitions are
// compiled into //chrome/browser/ui/views/frame:browser_view; this header needs nothing of Crescent's.
#ifndef CRESCENT_CRASH_NOTE_H_
#define CRESCENT_CRASH_NOTE_H_

#include "base/memory/weak_ptr.h"

class BrowserWindowInterface;

namespace views {
class Widget;
}

namespace crescent {

// Opens the note over the window of `browser`; nothing happens when that window has gone. The bubble's button: it closes nothing, so Restore works afterwards.
void OpenCrashNote(base::WeakPtr<BrowserWindowInterface> browser);
// The same over `parent` (Settings, which is a window of its own over the browser's).
void OpenCrashNoteOver(base::WeakPtr<BrowserWindowInterface> browser, base::WeakPtr<views::Widget> parent);

}  // namespace crescent

#endif  // CRESCENT_CRASH_NOTE_H_
