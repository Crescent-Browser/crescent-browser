// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/view_utils.h"
#include "ui/base/metadata/metadata_header_macros.h"
namespace crescent {
// Numeric command IDs can also occur on native child views. Locate our custom
// controls by type so a hidden toolbar command cannot mask the real control.
template <class T> T* FindLibraryControl(views::View* root) {
 if(!root) return nullptr;
 if(auto* result=views::AsViewClass<T>(root)) return result;
 for(const auto& child:root->children()) if(auto* result=FindLibraryControl<T>(child.get())) return result;
 return nullptr;
}

class LibrarySearchField : public views::Textfield {
 METADATA_HEADER(LibrarySearchField, views::Textfield)
 public:
  LibrarySearchField();
  void OnPaint(gfx::Canvas* canvas) override;
  void OnThemeChanged() override;
};
// Shared quiet hover/pressed treatment for Library and footer controls.
class LibraryTextButton : public views::LabelButton {
  METADATA_HEADER(LibraryTextButton, views::LabelButton)
 public:
  LibraryTextButton(PressedCallback callback, const std::u16string& text, bool selected = false);
  void SetSelected(bool selected);
  bool is_selected() const { return selected_; }
  void SetTextSizeDelta(int delta);
  void OnThemeChanged() override;
 protected:
  void StateChanged(ButtonState old_state) override;
 private:
  void UpdateBackground();
  bool selected_;
};
}
