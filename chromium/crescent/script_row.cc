// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/script_row.h"

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "crescent/library_controls.h"
#include "crescent/script_marks.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/text_constants.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"

namespace crescent {

namespace {

constexpr int kScriptRowHeight = 28;
constexpr int kStopAllItem = 1;

class ScriptRow : public views::BoxLayoutView, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(ScriptRow, views::BoxLayoutView)

 public:
  ScriptRow() {
    SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    auto* button = AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&ScriptRow::OpenMenu, base::Unretained(this)), std::u16string()));
    button->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    button->SetPreferredSize(gfx::Size(0, kScriptRowHeight));
    button->GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kMenu);
    SetFlexForView(button, 1);
    button_ = button;
    changed_ = AddScriptMarksChanged(base::BindRepeating(&ScriptRow::Refresh, base::Unretained(this)));
    Refresh();
  }
  ScriptRow(const ScriptRow&) = delete;
  ScriptRow& operator=(const ScriptRow&) = delete;
  ~ScriptRow() override = default;

  // ui::SimpleMenuModel::Delegate:
  void ExecuteCommand(int command_id, int event_flags) override {
    if (command_id == kStopAllItem) StopAllScripts();
  }

 private:
  void Refresh() {
    const size_t sessions = ScriptSessionCount();
    const bool show = sessions > 0;
    if (show) {
      const std::u16string words = base::NumberToString16(sessions) + (sessions == 1 ? u" script connected" : u" scripts connected");
      button_->SetText(words);
      button_->GetViewAccessibility().SetName(words);
    }
    if (GetVisible() == show) return;
    SetVisible(show);
    PreferredSizeChanged();
  }

  void OpenMenu() {
    menu_runner_.reset();  // before the model it shows
    menu_ = std::make_unique<ui::SimpleMenuModel>(this);
    menu_->AddItem(kStopAllItem, u"Stop all scripts");
    menu_runner_ = std::make_unique<views::MenuRunner>(menu_.get(), views::MenuRunner::HAS_MNEMONICS);
    menu_runner_->RunMenuAt(GetWidget(), nullptr, button_->GetBoundsInScreen(), views::MenuAnchorPosition::kTopLeft, ui::mojom::MenuSourceType::kMouse);
  }

  raw_ptr<LibraryTextButton> button_ = nullptr;
  std::unique_ptr<ui::SimpleMenuModel> menu_;
  std::unique_ptr<views::MenuRunner> menu_runner_;
  base::CallbackListSubscription changed_;
};

BEGIN_METADATA(ScriptRow)
END_METADATA

}  // namespace

std::unique_ptr<views::View> CreateScriptRow() { return std::make_unique<ScriptRow>(); }

}  // namespace crescent
