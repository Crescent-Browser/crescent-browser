// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/row_glide.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/time/time.h"
#include "chrome/browser/ui/views/tabs/common/tab_view.h"
#include "ui/compositor/layer.h"
#include "ui/views/view_utils.h"

namespace crescent {
namespace {
int& Drops() {
  static int drops = 0;
  return drops;
}
}  // namespace

ScopedRowDrop::ScopedRowDrop() {
  ++Drops();
}
ScopedRowDrop::~ScopedRowDrop() {
  --Drops();
}
// static
bool ScopedRowDrop::Active() {
  return Drops() > 0;
}

// static
RowGlide& RowGlide::Get() {
  static base::NoDestructor<RowGlide> glide;
  return *glide;
}

RowGlide::RowGlide() = default;
RowGlide::~RowGlide() = default;

void RowGlide::Begin(views::View* row, views::View* strip, bool upward, RaisePinnedList raise) {
  auto& slot = strips_[strip];
  if (!slot) slot = std::make_unique<Strip>();
  Strip& state = *slot;
  Watch(strip);
  state.raise = std::move(raise);
  for (views::View* up = row->parent(); up; up = up->parent()) {
    if (up->layer() && up->layer()->GetMasksToBounds()) {
      Watch(up);
      state.unmasked.push_back(up);
      up->layer()->SetMasksToBounds(false);
    }
    if (up == strip) break;
  }
  if (!state.rows.contains(row)) {
    Watch(row);
    if (auto* tab = views::AsViewClass<TabView>(row)) tab->CrescentSetGlideBackdrop(true);
  }
  state.rows[row] = upward;
  Stack(strip, state);
  state.timer.Start(FROM_HERE, base::Milliseconds(260), base::BindOnce(&RowGlide::End, base::Unretained(this), strip));
}

void RowGlide::Watch(views::View* view) {
  if (std::ranges::find(watched_, view) != watched_.end()) return;
  watched_.push_back(view);
  view->AddObserver(this);
}

// The pinned list is above Today's exactly while a row of this strip is on its way up into it.
void RowGlide::Stack(views::View* strip, Strip& state) {
  const bool up = std::ranges::any_of(state.rows, [](const auto& row) { return row.second; });
  if (up == state.raised) return;
  state.raised = up;
  state.raise.Run(strip, up);
}

void RowGlide::End(views::View* strip) {
  const auto found = strips_.find(strip);
  if (found == strips_.end()) return;
  std::unique_ptr<Strip> state = std::move(found->second);
  strips_.erase(found);
  for (const auto& [row, upward] : state->rows)
    if (auto* tab = views::AsViewClass<TabView>(row)) tab->CrescentSetGlideBackdrop(false);
  for (views::View* view : state->unmasked)
    if (view->layer()) view->layer()->SetMasksToBounds(true);
  if (state->raised) state->raise.Run(strip, false);
}

void RowGlide::OnViewBoundsChanged(views::View* view) {
  for (const auto& [strip, state] : strips_)
    if (state->rows.contains(view)) view->SchedulePaint();
}

void RowGlide::OnViewIsDeleting(views::View* view) {
  std::erase(watched_, view);
  view->RemoveObserver(this);
  strips_.erase(view);  // (a strip that goes: its timer goes with it)
  for (const auto& [strip, state] : strips_) {
    state->rows.erase(view);
    std::erase(state->unmasked, view);
  }
}

}  // namespace crescent
