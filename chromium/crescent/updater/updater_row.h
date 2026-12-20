// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's update row (docs/plans/in-app-updater.md, "The row"): one calm line directly above the Space bar, shown only while an update is
// available, downloading or ready. A found update downloads by itself: "Downloading v0.1.2 (45%)" shows it, "Restart to update to v0.1.2"
// restarts; "Update available · v0.1.2" (a download that failed) starts it again; a small close button hides it until a newer version. Compiled with the browser view; the sidebar adds it in patch 0011
// (vertical_tab_strip_region_view.cc), below Now Playing. Outside macOS it is an empty view that is never shown.
#ifndef CRESCENT_UPDATER_UPDATER_ROW_H_
#define CRESCENT_UPDATER_UPDATER_ROW_H_

#include <memory>

class BrowserWindowInterface;
namespace views {
class View;
}

namespace crescent::updater {

std::unique_ptr<views::View> CreateUpdateRow(BrowserWindowInterface* browser);

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_UPDATER_ROW_H_
