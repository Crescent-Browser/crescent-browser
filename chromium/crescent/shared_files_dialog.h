// Copyright 2026 Crescent Authors. MIT License.
// The two dialogs of a shared setup file (docs/plans/v0.2/step-8.md, section 5, row 8.14): "Share my setup…" and "Open a shared file…". What may leave and what may be added is
// native/core/config/bundle.h, the files are native/core/config/bundle_disk.h, and what only the browser knows is shared_files.h.
//
// Settings > Advanced is the one place that opens them. No command, verb of `crescent`, link, file type or drop does, so no page and no program can put a shared file in front of a
// person. POSIX only. The definitions are compiled into //chrome/browser/ui/views/frame:browser_view (0030-shared-files.patch); this header needs nothing of Crescent's.
#ifndef CRESCENT_SHARED_FILES_DIALOG_H_
#define CRESCENT_SHARED_FILES_DIALOG_H_

#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"

class BrowserWindowInterface;

namespace views {
class Widget;
}

namespace crescent {

// Why neither can be used now, as a sentence for the person, or empty. Safe mode, and a run that does not change the person's config folder.
std::u16string SharedFilesOff();

// The words of the search engines of every Profile; none while those of one are not known (a Profile that is not open, or one whose engines are still read: they are then asked for).
std::optional<std::vector<std::string>> SearchWordsNow();

// Told what to say beside the buttons while no dialog is open to say it. May run when the page has gone: bind it to a weak pointer.
using SharedFilesSaid = base::RepeatingCallback<void(const std::u16string&)>;

// Over `parent` (Settings, which is a window of its own over the browser's). One dialog at a time in the whole browser: a second press brings the open one forward.
void ShareSetup(base::WeakPtr<BrowserWindowInterface> browser, base::WeakPtr<views::Widget> parent, SharedFilesSaid said);
void OpenSharedFile(base::WeakPtr<BrowserWindowInterface> browser, base::WeakPtr<views::Widget> parent, SharedFilesSaid said);

}  // namespace crescent

#endif  // CRESCENT_SHARED_FILES_DIALOG_H_
