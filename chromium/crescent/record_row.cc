// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/record_row.h"

#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "crescent/library_controls.h"
#include "crescent/record_page.h"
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

constexpr int kRecordRowHeight = 28;

class RecordRow : public views::BoxLayoutView {
  METADATA_HEADER(RecordRow, views::BoxLayoutView)

 public:
  RecordRow() {
    SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    words_ = AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&RecordRow::OpenMenu, base::Unretained(this)), std::u16string()));
    words_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    words_->SetPreferredSize(gfx::Size(0, kRecordRowHeight));
    words_->GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kMenu);
    SetFlexForView(words_, 1);
    stop_ = AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&RecordRow::Press, base::Unretained(this)), u"Stop"));
    changed_ = AddRecordPageChanged(base::BindRepeating(&RecordRow::Refresh, base::Unretained(this)));
    Refresh();
  }
  RecordRow(const RecordRow&) = delete;
  RecordRow& operator=(const RecordRow&) = delete;
  ~RecordRow() override = default;

 private:
  void Refresh() {
    const std::optional<RecordPageState> state = GetRecordPageState();
    if (state) {
      const std::u16string words = RecordPageWords(*state);
      words_->SetText((state->saved ? u"" : u"\u25CF  ") + words);
      words_->GetViewAccessibility().SetName(words);
      stop_->SetVisible(!state->making);
      stop_->SetText(state->saved ? u"Done" : u"Stop");
      stop_->GetViewAccessibility().SetName(state->saved ? u"Done with This Recording" : u"Stop Recording");
    }
    if (GetVisible() == state.has_value()) return;
    SetVisible(state.has_value());
    PreferredSizeChanged();
  }

  void Press() {
    const std::optional<RecordPageState> state = GetRecordPageState();
    if (!state) return;
    state->saved ? DismissSavedRecording() : StopRecordingPage();
  }

  void OpenMenu() {
    menu_runner_.reset();  // before the model it shows
    menu_ = CreateRecordPageMenu();
    if (!menu_) return;
    menu_runner_ = std::make_unique<views::MenuRunner>(menu_.get(), views::MenuRunner::HAS_MNEMONICS);
    menu_runner_->RunMenuAt(GetWidget(), nullptr, words_->GetBoundsInScreen(), views::MenuAnchorPosition::kTopLeft, ui::mojom::MenuSourceType::kMouse);
  }

  raw_ptr<LibraryTextButton> words_ = nullptr;
  raw_ptr<LibraryTextButton> stop_ = nullptr;
  std::unique_ptr<ui::SimpleMenuModel> menu_;
  std::unique_ptr<views::MenuRunner> menu_runner_;
  base::CallbackListSubscription changed_;
};

BEGIN_METADATA(RecordRow)
END_METADATA

}  // namespace

std::unique_ptr<views::View> CreateRecordRow() { return std::make_unique<RecordRow>(); }

}  // namespace crescent
