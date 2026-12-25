// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's widget slot (v0.2 step 7, row 18): the one-line rows of layout.toml's widgets, under the Favorites (sidebar.top) or above the footer (sidebar.bottom),
// each a button with a text, a badge, a tooltip and a tone, drawn as plain text. What a row says, which rows there are and in what order are the core's
// (native/core/config/mod_widgets.h and script_widgets.h); a click on a mod's line does what the mod's manifest says, one on the line of the person's own program what
// `on_click` says, and nothing else. While a window shows a slot, the programs of its lines run (crescent/script_widgets.h). The view
// takes no room with nothing to show, and in a Private or Guest window there is nothing. It is compiled with the browser view; 0018-mod-widgets.patch adds it.
#ifndef CRESCENT_SIDEBAR_WIDGETS_H_
#define CRESCENT_SIDEBAR_WIDGETS_H_

#include <memory>

class BrowserWindowInterface;

namespace views {
class View;
}

namespace crescent {

// `bottom`: the sidebar.bottom slot, else sidebar.top.
std::unique_ptr<views::View> CreateSidebarWidgets(BrowserWindowInterface* browser, bool bottom);

}  // namespace crescent

#endif  // CRESCENT_SIDEBAR_WIDGETS_H_
