// Copyright 2026 Crescent Authors. MIT License.
// Taking a snapshot on the desktop (docs/page-snapshots.md sections 1, 4 and 7): Take Snapshot (Cmd+Shift+D) opens "Snapshot to"
// (crescent/snapshot_panel.cc); saving reads the page with the shared extractor in an isolated world, takes each picture and non-text part as a
// screenshot through the DevTools protocol in process, writes Crescent Snapshot HTML with the shared writer (WebP from Skia's libwebp), keeps the file
// (crescent/snapshot_store.h) and adds a snapshot tab to the chosen Space. Compiled with the browser view.
#ifndef CRESCENT_SNAPSHOT_CAPTURE_H_
#define CRESCENT_SNAPSHOT_CAPTURE_H_

#include <string>

#include "base/functional/callback.h"

class BrowserWindowInterface;
class GURL;
class Profile;

namespace content {
class WebContents;
}
namespace tabs {
class TabInterface;
}

namespace crescent {

// Why the window's page can't be taken now, or empty when it can (the Tab menu and the command bar show it on the disabled command).
std::u16string SnapshotDisabledReason(BrowserWindowInterface* browser);
bool CanTakeSnapshot(BrowserWindowInterface* browser);
// The same for any tab's page (the tab menu's Take Snapshot…).
std::u16string SnapshotPageReason(content::WebContents* contents);

// The command: opens "Snapshot to" for the window's page, or says why it can't.
void TakeSnapshotCommand(BrowserWindowInterface* browser);

// The extractor's instant check on the page, for "Snapshot to": whether it can be taken at all (and why not), and whether Reader has an article.
struct SnapshotPrecheck {
  bool ok = true;
  std::u16string reason;
  bool reader = false;
  bool pdf = false;  // a PDF: read whole by the PDF reader, with no Reader of its own
  bool picture = false;  // a picture opened as a page
};
void PrecheckSnapshot(content::WebContents* contents, base::OnceCallback<void(SnapshotPrecheck)> done);

// Takes the page in `contents` into the Space `space` ("page" or "reader"). Says how it went in a notice on `browser`.
void TakeSnapshot(BrowserWindowInterface* browser, content::WebContents* contents, const std::string& space, const std::string& mode);

// A snapshot tab: its live page.
bool IsSnapshotTab(const tabs::TabInterface* tab);
void OpenLivePage(BrowserWindowInterface* browser, tabs::TabInterface* tab);
void CopyLivePageLink(tabs::TabInterface* tab);
bool CanOpenLivePage(BrowserWindowInterface* browser);  // the window's active tab is a snapshot
void OpenActiveLivePage(BrowserWindowInterface* browser);

// A notice about snapshots on `browser` (a reason it can't be taken, that it was saved).
void ShowSnapshotNotice(BrowserWindowInterface* browser, const std::u16string& text);

// The notice's "Open": the snapshot tab saved last in this window.
void OpenLastSnapshot(BrowserWindowInterface* browser);

// Opens `url` in a new foreground tab right after `contents`'s tab (the snapshot viewer's Open Live Page).
void OpenBeside(content::WebContents* contents, const GURL& url);

}  // namespace crescent

#endif  // CRESCENT_SNAPSHOT_CAPTURE_H_
