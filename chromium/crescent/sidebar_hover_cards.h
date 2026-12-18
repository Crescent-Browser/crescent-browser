// Copyright 2026 Crescent Authors. MIT License.
//
// When the sidebar may show a tab's hover card. Pure rules, no Chromium types (tested in sidebar_policy_smoke); the views call them
// (TabView::UpdateHoverCard, TabDragHandler, SidebarRowDrag).
//
// Two rules:
//  - While any drag is going on in the sidebar (a tab drag, the line drag, Chromium's live drag, the ghost of a folder pin, a folder or a
//    snoozed row), no card shows and none opens: a card over the rows hides the place a drop is aimed at.
//  - After a drag ends, no card opens from a hover until the pointer has really moved again. A drag's last frames leave rows sliding under a
//    still pointer, and views say "mouse entered" for them with synthesized events: those are not the person pointing at a row.
// A card that comes from the keyboard (focus) is held only while dragging.
#ifndef CRESCENT_SIDEBAR_HOVER_CARDS_H_
#define CRESCENT_SIDEBAR_HOVER_CARDS_H_

namespace crescent {

class HoverCardGate {
 public:
  // Drags nest: a tab drag and a row drag are never both on, but a handler handing its drag to another window's may overlap them.
  void DragBegan() {
    ++drags_;
    waiting_for_pointer_ = false;
  }
  void DragEnded() {
    if (drags_ == 0) return;
    if (--drags_ == 0) waiting_for_pointer_ = true;
  }
  // A pointer event reached a row. `synthesized` ones (views repeating the last position after a layout) do not count as the pointer moving.
  void PointerMoved(bool synthesized) {
    if (drags_ == 0 && !synthesized) waiting_for_pointer_ = false;
  }
  bool dragging() const { return drags_ > 0; }
  // Whether a card may be asked for. `from_pointer`: the request comes from the pointer entering a row (not from keyboard focus).
  bool Allows(bool from_pointer) const {
    if (drags_ > 0) return false;
    return !(from_pointer && waiting_for_pointer_);
  }

 private:
  int drags_ = 0;
  bool waiting_for_pointer_ = false;
};

// One for the process: there is one pointer, so at most one drag at a time, whichever window it is in. Defined in folder_views.cc (one object in
// the browser, not one per library that includes this); the smoke defines its own.
HoverCardGate& SidebarHoverCards();

// Held for as long as a drag goes on.
class HoverCardDragScope {
 public:
  HoverCardDragScope() { SidebarHoverCards().DragBegan(); }
  HoverCardDragScope(const HoverCardDragScope&) = delete;
  HoverCardDragScope& operator=(const HoverCardDragScope&) = delete;
  ~HoverCardDragScope() { SidebarHoverCards().DragEnded(); }
};

}  // namespace crescent

#endif  // CRESCENT_SIDEBAR_HOVER_CARDS_H_
