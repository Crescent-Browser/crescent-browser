// Copyright 2026 Crescent Authors. MIT License.
// A drag of pinned rows in the sidebar: the folders placed just before a dragged
// pin keep their places when the row moves, as when it leaves its list, so none
// follows it. They leave the pin only once the row moves, or the pointer asks
// for the row above them (crescent/sidebar_row_drop.h PinRowFolderStepAt), so
// that a folder never moves out from under a pointer on its way into it. A drag
// called off puts them back. Defined in crescent/folder_views.cc.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "base/memory/weak_ptr.h"
#include "base/values.h"

class BrowserWindowInterface;
namespace tabs {
class TabInterface;
}

namespace crescent {

struct SidebarFolderBlock;

struct PinRowDrag {
  base::WeakPtr<BrowserWindowInterface> window;
  std::vector<std::string> pins;     // The window's pins in order, by identity, as the drag began.
  std::vector<std::string> folders;  // Those placed just before a dragged pin then.
  std::vector<std::string> dragged;  // The dragged pins, by identity.
  base::DictValue before, left;      // The folders as they were, and as they are once they have left the dragged pins.
  bool gone = false;                 // `left` is in place.
};

// A drag of the tabs `dragged` begins; nothing changes yet. Nothing unless all are pins of one window's shown Space,
// in rows, with a folder just before one of them.
std::optional<PinRowDrag> BeginPinRowDrag(const std::vector<tabs::TabInterface*>& dragged);
// The dragged rows are about to move: the folders leave them.
void LeavePinRowFolders(PinRowDrag& drag);
// The pointer is at `y` over the pinned rows, which show `folders`.
void PinRowDragAt(PinRowDrag& drag, const std::vector<SidebarFolderBlock>& folders, int y);
// The drag is over. `moved_away`: a drop takes the pins elsewhere (a folder, a Space, a row, Today), which they leave
// the folders for. `called_off`: with the pins back in their first order, the folders go back too. Pins that went into another window (a tear-off,
// or a drop into another window's strip) leave the folders where they were: the window the drag was in gets its copies of them back in their places
// (window_pins.cc), and a folder that had left them would then show below them (crescent/sidebar_row_drop.h PinRowFoldersAfterDrag).
void FinishPinRowDrag(PinRowDrag drag, bool moved_away, bool called_off);

}  // namespace crescent
