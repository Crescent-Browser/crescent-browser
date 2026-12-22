// Copyright 2026 Crescent Authors. MIT License.
// The start page slot of a Profile and its tabs (crescent/start_pages.h). Defined with the empty page's own WebUI (start_page_ui.cc).
#ifndef CRESCENT_START_PAGES_PROFILE_H_
#define CRESCENT_START_PAGES_PROFILE_H_

class Profile;

namespace content {
class NavigationEntry;
class WebContents;
}

namespace crescent {

class StartPages;

// Null for a Private or Guest window, which is given nothing of the person's pages. Made on first use, when it starts reading pages.toml.
StartPages* StartPagesFor(Profile* profile);

// Whether `entry` of `contents` is a new tab's page or mod page that carries this Profile's mark and nobody has used (start_slot.h).
bool IsScheduledNewTab(content::WebContents* contents, const content::NavigationEntry* entry);

// Every tab of a regular Profile gets this once (boost_engine.cc, with the other page helpers): a key, a click or a scroll in the page takes the mark away, and a tab
// that waited for the files is filled once its page has loaded.
void AttachNewTabWatch(content::WebContents* contents);

}  // namespace crescent

#endif  // CRESCENT_START_PAGES_PROFILE_H_
