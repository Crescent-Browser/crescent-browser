// Copyright 2026 Crescent Authors. MIT License.
// The import sheet's review of one source Profile (visual import review,
// part 1): each Space as a tree the person can untick, beside the sidebar it
// becomes, with what stays behind said in words. The rules are in
// import_review.h; this is only the view.
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "crescent/import_review.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/view.h"

namespace views {
class Checkbox;
class Label;
class LabelButton;
class MenuRunner;
}  // namespace views

namespace crescent {

class ImportReviewPanel : public views::View, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(ImportReviewPanel, views::View)
 public:
  // `changed` runs after every tick or untick, with the choices as they now
  // stand.
  ImportReviewPanel(ImportReview review, ImportChoices choices,
                    base::RepeatingCallback<void(const ImportChoices&)> changed);
  ~ImportReviewPanel() override;

  const ImportChoices& choices() const { return choices_; }
  void SetControlsEnabled(bool enabled);

  // ui::SimpleMenuModel::Delegate (a Space's Look menu):
  bool IsCommandIdChecked(int command_id) const override;
  void ExecuteCommand(int command_id, int event_flags) override;

 private:
  struct RowView {
    std::string id;
    size_t space = 0;  // index into review_.spaces; npos for Favorites
    raw_ptr<views::Checkbox> box = nullptr;
    raw_ptr<views::View> holder = nullptr;
    bool fixed = false;  // brought or removed earlier: can't change
  };
  struct SpaceView {
    raw_ptr<views::Checkbox> box = nullptr;
    raw_ptr<views::LabelButton> look = nullptr;  // "Look: As it came" and its menu
    raw_ptr<views::LabelButton> toggle = nullptr;
    raw_ptr<views::View> rows = nullptr;
    bool open = false;
  };

  void Build();
  void BuildRows(size_t space);
  void Refresh();
  void RebuildPreview(const std::set<std::string>& comes);
  void SpaceTicked(size_t space);
  void RowTicked(const std::string& id);
  void BookmarksTicked();
  void ToggleSpace(size_t space);
  void ShowLookMenu(size_t space);
  void Changed();

  ImportReview review_;
  ImportChoices choices_;
  base::RepeatingCallback<void(const ImportChoices&)> changed_;
  std::vector<SpaceView> spaces_;
  std::vector<RowView> row_views_;
  // Every row by id, for Refresh (built once).
  std::map<std::string, const ImportReviewRow*> by_id_;
  raw_ptr<views::View> tree_ = nullptr;
  raw_ptr<views::View> preview_ = nullptr;
  raw_ptr<views::Checkbox> bookmarks_ = nullptr;
  size_t shown_space_ = 0;  // the Space the mini sidebar shows
  bool enabled_ = true;
  size_t menu_space_ = 0;  // the Space whose Look menu is open
  std::unique_ptr<ui::SimpleMenuModel> menu_model_;
  std::unique_ptr<views::MenuRunner> menu_runner_;
};

}  // namespace crescent
