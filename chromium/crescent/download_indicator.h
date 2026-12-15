// Copyright 2026 Crescent Authors. MIT License.
// What Chromium's download UI tells the download indicator
// (crescent/download_indicator_policy.h has the rules). Declarations only;
// defined in crescent/download_indicator.cc, compiled into
// //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <string>

#include "ui/gfx/geometry/rect.h"

class BrowserView;
class BrowserWindowInterface;
class DownloadBubbleUIController;
namespace base {
class FilePath;
}
namespace views {
class View;
class Widget;
}

namespace crescent {

// A new download's UI shows in `browser`, the window Chromium picked for it:
// `file`'s icon drops into the window's download button, or with the sidebar
// hidden into its bottom corner (reduced motion, a full-screen video and a
// window that is not on screen show nothing). True when the window shows
// downloads itself (a normal window): Chromium's own animation, toward its
// hidden toolbar button, then doesn't play.
bool ShowDownloadStarted(BrowserWindowInterface* browser, const base::FilePath& file);

// Shows, places or puts away the download count in the hidden sidebar's corner
// of `view`, a normal window, as it is laid out.
void LayoutDownloadCorner(BrowserView* view);
// That count's layout bounds in `view` while it shows; empty otherwise. No
// floating sidebar rises from there.
gfx::Rect ShownDownloadCorner(const BrowserView* view);
// Whether `point`, as the window is painted, is on it: it takes the pointer
// there, though it lies over the margin that drags the window.
bool DownloadCornerHit(const BrowserView* view, const gfx::Point& point);

// The count in the corner of `view` while it shows; null otherwise.
views::View* ShownDownloadCornerButton(BrowserView* view);

// Chromium's download popup is about to open in `browser`, a download having
// finished or being held. A normal window shows every download, its warning and
// its choices in its own recent downloads list, so the popup stays shut there;
// the warnings it would have shown start Chromium's clock when the person can see
// them (a list or the Library showing the row), not before.
// False where there is no list (app and popup windows), and where the popup
// would list a warning the window can't show now (ListStandsInFor): the popup
// opens, as Chromium has it.
bool KeepDownloadDetailsInList(BrowserWindowInterface* browser, DownloadBubbleUIController* popup);

// Whether `view`'s own list can show everything that must be seen of what
// `popup` would list, in its short list (`partial`) or its full one
// (crescent/download_choices.h, ListStandsInForPopup).
bool ListStandsInFor(BrowserView* view, DownloadBubbleUIController* popup, bool partial);

// Chromium's spoken download alerts ("... is dangerous"), said by the window:
// the popup's button, which would say them, is hidden. False where that button
// shows.
bool AnnounceDownloadAlert(BrowserView* view, const std::u16string& alert);

// The Downloads command while a download waits for a choice: opens the
// window's recent downloads list, on the keyboard. False when the command
// should open the Downloads page, as it always did. Defined in
// crescent/library_views.cc.
bool ShowWaitingDownloads(BrowserWindowInterface* browser);

// Chromium's popup, open on a warning page in `browser`, is about to turn to its
// own list of downloads (its Back button, or a scan that ended). A normal
// window's list is its own: true there, the caller closes `popup` and that list
// opens once it is gone. Defined in crescent/library_views.cc.
bool ReturnToDownloadList(BrowserWindowInterface* browser, views::Widget* popup);

}  // namespace crescent
