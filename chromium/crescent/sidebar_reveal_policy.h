// Copyright 2026 Crescent Authors. MIT License.
// When the sidebar's tab list scrolls a row into view by itself. Chromium's tab strip scrolls the newly active tab's row into view whenever the
// active tab changes and whenever the active row is moved between containers; in the sidebar that threw the person's place away: closing the
// active Today tab (or Clear) scrolled to wherever the next active tab is, and unpinning the active pin through its menu followed the row into Today.
// So in the vertical sidebar a removal's new active tab, the blank tab a Space keeps when it is emptied (while it is opened), the tab that becomes active when the active pin
// is unloaded, and a row that leaves the pins are not scrolled to. Everything else still is: choosing a tab, keyboard navigation, a new tab, a tab moved by dragging or between other containers. Pure (no
// Chromium types) so sidebar_policy_smoke checks it; used by the patch of chrome/browser/ui/views/tabs/common/root_tab_collection_node.cc.
#pragma once

namespace crescent {

// Held while Crescent opens the blank tab an emptied Space keeps (ShowBlankAfterTabClose): the tab is inserted and made active in one step, before it can be
// told apart from any other, so the places that would scroll to it ask this. Also held while the active pin is unloaded ("−", the Close Tab key on a pin)
// and the next tab is made active (TabStripModel::CloseWebContents): that selection is no removal either, and is not followed. It covers only that step,
// never a later selection of the same tab. (One thread.)
// (Defined once, in sidebar_reveal_policy.cc: a function-local static in a header would be one counter per shared library in a component build.)
int& SidebarRevealSuppressions();
inline bool SidebarRevealSuppressed() { return SidebarRevealSuppressions() > 0; }
class ScopedNoSidebarReveal {
 public:
  ScopedNoSidebarReveal() { ++SidebarRevealSuppressions(); }
  ~ScopedNoSidebarReveal() { --SidebarRevealSuppressions(); }
  ScopedNoSidebarReveal(const ScopedNoSidebarReveal&) = delete;
  ScopedNoSidebarReveal& operator=(const ScopedNoSidebarReveal&) = delete;
};

// The active tab changed: `removal` says the change closed a tab (TabStripModelChange::kRemoved), `suppressed` that it is the blank survivor tab being opened
// (ScopedNoSidebarReveal). Outside the vertical sidebar Chromium's rule is kept.
inline bool RevealsActiveTab(bool vertical_sidebar, bool removal, bool suppressed) {
  return !vertical_sidebar || !(removal || suppressed);
}

// A row moved from one container to another (or within one): a row that went from the pins to Today (an unpin) is not followed.
inline bool RevealsMovedRow(bool vertical_sidebar, bool from_pinned, bool to_pinned) {
  return !vertical_sidebar || !(from_pinned && !to_pinned);
}

}  // namespace crescent
