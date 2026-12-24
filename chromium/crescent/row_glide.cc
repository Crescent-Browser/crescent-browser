// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/row_glide.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/time/time.h"
#include "crescent/prism_views.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/canvas.h"
#include "ui/views/background.h"

namespace crescent {
namespace {

// The sidebar's backdrop under the row, painted again as it moves (the backdrop is not the same everywhere in the list).
class Wash : public views::Background {
 public:
  void Paint(gfx::Canvas* canvas, views::View* view) const override { PaintSidebarWashUnder(view, canvas); }
};

}  // namespace

// static
RowGlide& RowGlide::Get() {
  static base::NoDestructor<RowGlide> glide;
  return *glide;
}

RowGlide::RowGlide() = default;
RowGlide::~RowGlide() = default;

void RowGlide::Begin(views::View* row, views::View* strip, bool raise_pinned, RaisePinnedList raise) {
  for (views::View* up = row->parent(); up; up = up->parent()) {
    if (up->layer() && up->layer()->GetMasksToBounds()) {
      Watch(up);
      unmasked_.push_back(up);
      up->layer()->SetMasksToBounds(false);
    }
    if (up == strip) break;
  }
  if (std::ranges::find(rows_, row) == rows_.end()) {
    Watch(row);
    rows_.push_back(row);
    row->SetBackground(std::make_unique<Wash>());
  }
  if (raise_pinned) {
    strip_.SetView(strip);
    raise_ = std::move(raise);
    raised_ = true;
    raise_.Run(strip, true);
  }
  timer_.Start(FROM_HERE, base::Milliseconds(260), base::BindOnce(&RowGlide::End, base::Unretained(this)));
}

void RowGlide::Watch(views::View* view) {
  if (std::ranges::find(watched_, view) != watched_.end()) return;
  watched_.push_back(view);
  view->AddObserver(this);
}

void RowGlide::End() {
  for (views::View* row : rows_) row->SetBackground(nullptr);
  for (views::View* view : unmasked_)
    if (view->layer()) view->layer()->SetMasksToBounds(true);
  if (raised_ && strip_.view()) raise_.Run(strip_.view(), false);
  for (views::View* view : watched_) view->RemoveObserver(this);
  rows_.clear();
  unmasked_.clear();
  watched_.clear();
  strip_.SetView(nullptr);
  raised_ = false;
}

void RowGlide::OnViewBoundsChanged(views::View* view) {
  if (std::ranges::find(rows_, view) != rows_.end()) view->SchedulePaint();
}

void RowGlide::OnViewIsDeleting(views::View* view) {
  std::erase(rows_, view);
  std::erase(unmasked_, view);
  std::erase(watched_, view);
}

}  // namespace crescent
