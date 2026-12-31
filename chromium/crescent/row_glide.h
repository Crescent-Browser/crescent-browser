// Copyright 2026 Crescent Authors. MIT License.
// A row that glides between the pinned rows and Today (Cmd+D, Pin / Unpin: root_tab_collection_node.cc keeps its view and the strip's layout animation moves it)
// passes over other rows, and over the edge of the list it leaves. For the length of the movement:
//  - it has the sidebar's own backdrop behind all of it (TabView::CrescentSetGlideBackdrop: painted before the row's own fill, which keeps its highlight and hover), so no text shows through it from the rows it passes;
//  - the layers that clip at the edges of the two lists (they are as tall as their rows, so only a row gliding out of its list meets that clip) do not clip;
//    the sidebar's list around them still does, so the row never runs over the Space title or the footer;
//  - gliding up into the pins, the pinned list is drawn above Today's (TabStripView::CrescentRaisePinnedForGlide).
// Each strip (window) keeps its own: all of that is put back 260 ms after its last row started to glide (the layout animation is 200 ms), or when a view
// goes. The pinned list is drawn above only while some row of the strip is on its way up: a row that turns back is no longer.
//
// A dropped row does not glide: the drop is applied after the drag has ended, and whoever applies it holds a ScopedRowDrop.
#pragma once

#include <map>
#include <memory>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/timer/timer.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"

namespace crescent {

// Held while a dropped row is put where the drag showed it: its pinned state changes without the glide, as a drop always has.
class ScopedRowDrop {
 public:
  ScopedRowDrop();
  ScopedRowDrop(const ScopedRowDrop&) = delete;
  ScopedRowDrop& operator=(const ScopedRowDrop&) = delete;
  ~ScopedRowDrop();
  static bool Active();
};

// Raises (or lowers again) the pinned list above Today's in the strip.
using RaisePinnedList = base::RepeatingCallback<void(views::View* strip, bool raise)>;

class RowGlide : public views::ViewObserver {
 public:
  static RowGlide& Get();

  // `row` was just moved into the other list of `strip` (the strip's root view). `upward`: it is moving into the pinned list.
  void Begin(views::View* row, views::View* strip, bool upward, RaisePinnedList raise);

  // views::ViewObserver:
  void OnViewBoundsChanged(views::View* view) override;
  void OnViewIsDeleting(views::View* view) override;

 private:
  friend class base::NoDestructor<RowGlide>;
  // What is under way in one strip.
  struct Strip {
    std::map<views::View*, bool> rows;  // each with whether it is on its way up
    std::vector<raw_ptr<views::View>> unmasked;
    RaisePinnedList raise;
    bool raised = false;
    base::OneShotTimer timer;
  };

  RowGlide();
  ~RowGlide() override;

  void Watch(views::View* view);
  void Stack(views::View* strip, Strip& state);
  void End(views::View* strip);

  std::map<views::View*, std::unique_ptr<Strip>> strips_;
  std::vector<raw_ptr<views::View>> watched_;
};

}  // namespace crescent
