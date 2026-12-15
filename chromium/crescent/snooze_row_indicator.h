// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <string>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "ui/views/view.h"

namespace views {
class ContextMenuController;
class ImageButton;
class Label;
}

namespace crescent {

enum class SnoozeRowSurface;

// Shared by the tab card, the All Snoozed page and the sidebar. Its parent is
// the row button. A due pin supplies no wake action.
class SnoozeRowIndicator : public views::View {
  METADATA_HEADER(SnoozeRowIndicator, views::View)
 public:
  SnoozeRowIndicator(const std::u16string& text, base::RepeatingClosure wake,
                     views::ContextMenuController* row_menu, SnoozeRowSurface surface);
  void Update();
  void FocusWakeButton();
  void OnBoundsChanged(const gfx::Rect& previous) override;

 private:
  raw_ptr<views::View> rest_;
  raw_ptr<views::Label> label_;
  raw_ptr<views::ImageButton> wake_ = nullptr;
};

}  // namespace crescent
