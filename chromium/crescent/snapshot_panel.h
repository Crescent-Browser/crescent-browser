// Copyright 2026 Crescent Authors. MIT License.
// "Snapshot to" (docs/page-snapshots.md section 7): the Spaces, the current one selected, a box that finds one as you type, and "Save as: Full Page |
// Reader" below. Return saves to the selected Space, Tab switches Save as, Escape cancels; so Cmd+Shift+D, Return is the quick path. Compiled with the
// browser view.
#ifndef CRESCENT_SNAPSHOT_PANEL_H_
#define CRESCENT_SNAPSHOT_PANEL_H_

class BrowserWindowInterface;

namespace content {
class WebContents;
}

namespace crescent {

void ShowSnapshotPanel(BrowserWindowInterface* browser, content::WebContents* contents);

}  // namespace crescent

#endif  // CRESCENT_SNAPSHOT_PANEL_H_
