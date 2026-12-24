// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <optional>
#include <string>
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "ui/events/event_handler.h"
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

// Keys and clicks anywhere in a view, before the control they go to: a key shows the focus ring of the control that has the keyboard (as a
// page's :focus-visible), a click hides it. A control of the view's filter panel follows it through UseLibraryRing.
class LibraryKeyboardWatch : public ui::EventHandler {
 public:
  explicit LibraryKeyboardWatch(views::View* view);
  ~LibraryKeyboardWatch() override;
  // Whether the keyboard is in use in the view: a key was pressed in it since its last click.
  bool rings() const { return rings_; }
  base::WeakPtr<const LibraryKeyboardWatch> GetWeakPtr() const { return weak_.GetWeakPtr(); }
  void OnKeyEvent(ui::KeyEvent* event) override;
  void OnMouseEvent(ui::MouseEvent* event) override;
 private:
  void SetRings(bool on);
  raw_ptr<views::View> view_;
  bool rings_ = false;
  base::WeakPtrFactory<const LibraryKeyboardWatch> weak_{this};
};
// The focus ring of `button` shows while it has the keyboard and the keyboard is in use in its page (`watch`), and has its shape (`radius`; none: a pill).
// A click moves the keyboard into a filter panel or back to its Filter button without a ring.
void UseLibraryRing(views::Button* button, std::optional<int> radius, base::WeakPtr<const LibraryKeyboardWatch> watch);
// One toggle chip of a filter panel: a rounded pill that is filled while it is on. A focusable toggle button (Space switches it, and
// Return, which Views leaves out on macOS) whose accessible name is `name`, pressed state included.
class LibraryFilterChip : public views::LabelButton {
  METADATA_HEADER(LibraryFilterChip, views::LabelButton)
 public:
  LibraryFilterChip(base::WeakPtr<const LibraryKeyboardWatch> watch, const std::u16string& text, const std::u16string& name, bool on,
                    base::RepeatingCallback<void(bool)> changed);
  ~LibraryFilterChip() override;
  bool is_on() const { return on_; }
  // Another text and name, the chip and its focus staying.
  void SetLook(const std::u16string& text, const std::u16string& name);
  bool OnKeyPressed(const ui::KeyEvent& event) override;
  // A long name (a Space's can have 256 characters) stops at a width and shows its start.
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available) const override;
  void OnThemeChanged() override;
 protected:
  void StateChanged(ButtonState old_state) override;
 private:
  static constexpr float kRadius = 15;
  static constexpr int kMaxWidth = 220;
  void Toggle();
  // Its accessible name, and its tooltip where that says more than the text shown.
  void SetTip(const std::u16string& name);
  SkColor Ink() const;
  // Button resets the checked state each time the button's state changes (hover, press): this keeps it.
  void UpdateAccessibleCheckedState() override;
  void Update();
  void UpdateBackground();
  bool on_;
  base::RepeatingCallback<void(bool)> changed_;
};
// Chips side by side, onto the next line when a line is full.
class LibraryChipWrap : public views::View {
  METADATA_HEADER(LibraryChipWrap, views::View)
 public:
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available) const override;
  void Layout(PassKey) override;
 private:
  static constexpr int kGap = 6;
  // The size the chips take in `width` (one line when unbounded); with `apply`, puts them there.
  gfx::Size Place(std::optional<int> width, bool apply) const;
};
// The panel that unfolds under a page's search field (Filter, Done, Esc): `panel` gets its title row, `title` with a Done button that runs `done`...
void AddLibraryFilterTitle(views::View* panel, const std::u16string& title, base::RepeatingClosure done, base::WeakPtr<const LibraryKeyboardWatch> watch);
// ... and a labelled row of chips for each question: the chips are returned (the label is the view before them, as SetLibraryFilterSectionVisible
// leaves a row out with its label).
LibraryChipWrap* AddLibraryFilterSection(views::View* panel, const std::u16string& question);
void SetLibraryFilterSectionVisible(LibraryChipWrap* chips, bool visible);
}
