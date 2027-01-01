// Copyright 2026 Crescent Authors. MIT License.
// Renaming a tab where it is listed: a double click on a row of the sidebar (a Today tab, a pin at the top level, a pin in a folder) turns its
// title into a text field in place, as Arc does, with the present name selected. Return, Tab or a click elsewhere saves it as the tab's own name
// (the one Rename Tab… sets, which syncs), Escape cancels, an empty field gives the page's own title back. The rules are in
// row_rename_policy.h. Definitions are compiled into //chrome/browser/ui/views/frame:browser_view, as the other sidebar code.
//
// The field belongs to the tab, not to the row: a row that is made again (the sidebar refreshes often), moved or hidden by a scroll takes the
// field back, text and selection kept, and a tab that closes ends it. One field at a time, in any window.
//
// A new folder is named the same way (BeginFolderNaming): it is in the sidebar already, called "New Folder", and its row has an empty field with that
// name in grey; what is typed becomes its name, and left empty, or cancelled, it stays "New Folder". The rows of the Spaces page's cards
// (sidebar_row_list.h) are rows like the sidebar's.
#pragma once

#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "build/build_config.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/rect.h"

class BrowserWindowInterface;
class Profile;
namespace ui {
class Event;
}
namespace tabs {
class TabInterface;
}
namespace views {
class Label;
class View;
class Widget;
}

namespace crescent {

// A row of the sidebar that shows one tab's title, or a folder's name. TabView (tabs of the vertical strip), the folder panel's pin and folder rows, and
// the rows of a card of the Spaces page are these.
class RenameRow {
 public:
  virtual views::View* RenameView() = 0;
  // The row's title; null for a row that paints it itself (RenameTitle says what it paints).
  virtual views::Label* RenameLabel();
  struct Title {
    std::u16string text;
    gfx::FontList font;
    SkColor ink = SK_ColorTRANSPARENT;
  };
  virtual Title RenameTitle();
  // The tab this row shows; null when this row cannot be renamed in place (a Favorites tile, a page of a split view, tabs on top).
  virtual tabs::TabInterface* RenameTab() = 0;
  // The folder this row is of, by its id; empty for any other row.
  virtual std::string RenameFolder();
  // Where the title may be written, in the row's coordinates: from where its text starts to where the buttons at the right end begin.
  // Empty when the row is too narrow (the collapsed sidebar).
  virtual gfx::Rect RenameArea() = 0;
  // While a field is on the row it draws only `prefix` of its title (the emoji and the mark that come before the name); nullopt: its
  // whole title again. The row keeps that through its own updates of the title.
  virtual void SetRenamePrefix(std::optional<std::u16string> prefix) = 0;

 public:
  virtual ~RenameRow() = default;
};

// A row that was added to a window or taken out of one, and one that is about to be deleted: the rows tell this to the registry that finds
// the row to rename and gives a field back to a row made again.
void RenameRowAdded(RenameRow* row);
// `view_stays`: the row's view lives on, for another row (a list that gives its views back to a pool): the field is taken out of it.
void RenameRowRemoved(RenameRow* row, bool view_stays = false);

// Told of every press on a row that can be renamed: whether `click_count` makes it the second of a double click on the same tab. In a folder sorted by when its pins were opened the first click
// moves its pin to the top, and the second one is on another.
bool IsSecondPressOnRow(RenameRow* row, int click_count);

// Keeps every folder's rows as they are until the button or finger of `press` is let go.
void HoldRowsForClick(views::Widget* widget, const ui::Event& press);

// Starts renaming `row`'s tab in place, a moment from now (after the click that asked has done its work). Does nothing when the row has no
// tab to rename.
void RequestRowRename(RenameRow* row);

// Starts renaming `tab` in place on the row that shows it, when one is shown (Rename Tab… in a menu). False: no such row is visible, and
// the caller opens the dialog.
bool BeginRowRenameFor(tabs::TabInterface* tab);
// The same, on a row of the window the person is in, which may be another one than the tab's (a card of the Spaces page).
bool BeginRowRenameInFront(tabs::TabInterface* tab);

// Names the folder `folder` of `profile`, just made, on its row in `window`, as soon as that row is there (it may still have to be built, or scrolled to:
// `reveal` runs before each look for it, when given). When no row comes the folder keeps the name it has.
void BeginFolderNaming(Profile* profile, const std::string& folder, views::Widget* window, base::RepeatingClosure reveal = {});

// Saves what is typed in a name field now and ends it, at once. For anything that is about to act on the tab or the window: a command, a window that
// starts to close (before the session or the restore record is written). CommitRowRenameForCommand leaves the editing commands alone (Cut, Copy and Paste
// run in the field itself). Escape pressed before still cancels.
void CommitRowRename();
// Escape is a command too while a page loads or Find is open (IDC_CLOSE_FIND_OR_STOP), and comes here before the field: then the rename is cancelled, and
// true says that the key was for that (the page goes on loading).
bool CommitRowRenameForCommand(int command);

// Whether this key of a page (its code, pressed or let go, a repeat of one held down) belongs to the press that ended a rename: the page got the keyboard
// while the key was still down, and is not told of it (a Return held a little long would send a form). BrowserView::PreHandleKeyboardEvent asks.
bool EndedRename(int key_code, bool pressed, bool repeat);

// Keeps the rows of `browser`'s folders as they are until the returned closure runs or goes (folder_views.cc).
base::ScopedClosureRunner HoldFolderRows(BrowserWindowInterface* browser);

// Whether `tab` is being renamed in a row now.
bool IsRenamingTab(const tabs::TabInterface* tab);

#if BUILDFLAG(IS_WIN)
// Windows takes two quick presses for a double click also when only the second was on the title bar (the first on the last tab's close button, the
// second on what is empty sidebar by then), and maximizes. In `widget`'s window the title bar gets a double click only when both presses were on it,
// as macOS zooms (patch 0007).
void KeepDoubleClicksToTitleBar(views::Widget* widget);
#endif

}  // namespace crescent
