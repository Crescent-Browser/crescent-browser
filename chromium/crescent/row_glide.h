// Copyright 2026 Crescent Authors. MIT License.
// A row that glides between the pinned rows and Today (Cmd+D, Pin / Unpin: root_tab_collection_node.cc keeps its view and the strip's layout animation moves it)
// passes over other rows, and over the edge of the list it leaves. For the length of the movement:
//  - it has the sidebar's own backdrop behind all of it (TabView::CrescentSetGlideBackdrop: painted before the row's own fill, which keeps its highlight and hover), so no text shows through it from the rows it passes;
//  - the layers that clip at the edges of the two lists (they are as tall as their rows, so only a row gliding out of its list meets that clip) do not clip;
//    the sidebar's list around them still does, so the row never runs over the Space title or the footer;
//  - gliding up into the pins, the pinned list is drawn above Today's (TabStripView::CrescentRaisePinnedForGlide).
// All of that is put back 260 ms after the last row started to glide (the layout animation is 200 ms), or when a view goes.
#pragma once

#include <vector>

#include "base/functional/callback.h"
#include "base/no_destructor.h"
#include "base/timer/timer.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_tracker.h"

namespace crescent {

// Raises (or lowers again) the pinned list above Today's in the strip.
using RaisePinnedList = base::RepeatingCallback<void(views::View* strip, bool raise)>;

class RowGlide : public views::ViewObserver {
 public:
  static RowGlide& Get();

  // `row` was just moved into the other list of `strip` (the strip's root view). `raise_pinned`: it is moving into the pinned list.
  void Begin(views::View* row, views::View* strip, bool raise_pinned, RaisePinnedList raise);

  // views::ViewObserver:
  void OnViewBoundsChanged(views::View* view) override;
  void OnViewIsDeleting(views::View* view) override;

 private:
  friend class base::NoDestructor<RowGlide>;
  RowGlide();
  ~RowGlide() override;

  void Watch(views::View* view);
  void End();

  std::vector<views::View*> rows_, unmasked_, watched_;
  views::ViewTracker strip_;
  RaisePinnedList raise_;
  bool raised_ = false;
  base::OneShotTimer timer_;
};

}  // namespace crescent
