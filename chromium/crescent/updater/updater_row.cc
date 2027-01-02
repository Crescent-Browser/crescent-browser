// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's update row (updater_row.h).
#include "crescent/updater/updater_row.h"

#include <memory>

#include "build/build_config.h"
#include "ui/views/view.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/library_controls.h"
#include "crescent/updater/updater_service.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/text_constants.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"

namespace crescent::updater {
namespace {

constexpr int kRowHeight = 28;
constexpr int kCloseWidth = 24;

class UpdateRow : public views::BoxLayoutView, public UpdaterService::Observer {
  METADATA_HEADER(UpdateRow, views::BoxLayoutView)

 public:
  UpdateRow() {
    SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    // The main button fills the row; Return and Space press it like any button, and its name is the row's text.
    auto* main = AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&UpdateRow::OnMainPressed, base::Unretained(this)), std::u16string()));
    main->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    main->SetPreferredSize(gfx::Size(0, kRowHeight));
    SetFlexForView(main, 1);
    main_ = main;
    auto* close = AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&UpdateRow::OnClosePressed, base::Unretained(this)), u"×"));
    close->SetPreferredSize(gfx::Size(kCloseWidth, kRowHeight));
    close->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(6, 2)));  // (with a button's usual sides Windows' wider × has no room and is not drawn)
    close->GetViewAccessibility().SetName(u"Hide this update until the next version");
    close->SetTooltipText(u"Hide this update until the next version");
    close_ = close;
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    GetViewAccessibility().SetName(u"Update");
    if (auto* service = UpdaterService::Get()) observation_.Observe(service);
    Refresh();
  }

  // UpdaterService::Observer:
  void OnUpdaterChanged() override { Refresh(); }

 private:
  void Refresh() {
    auto* service = UpdaterService::Get();
    const bool show = service && service->state().RowVisible();
    SetVisible(show);
    if (!show) return;
    const update::Updater& state = service->state();
    const std::u16string text = base::UTF8ToUTF16(state.RowText());
    main_->SetText(text);
    main_->GetViewAccessibility().SetName(text);
    main_->SetTooltipText(text);
    // A download in progress or a swap being prepared cannot be pressed; nor can it be dismissed.
    main_->SetEnabled(state.RowClickable());
    close_->SetVisible(state.RowClickable());
    PreferredSizeChanged();
  }

  void OnMainPressed() {
    auto* service = UpdaterService::Get();
    if (!service) return;
    switch (service->state().phase()) {
      case update::Phase::kAvailable: service->StartDownload(); break;
      case update::Phase::kReady: service->RestartToUpdate(); break;
      default: break;
    }
  }
  void OnClosePressed() {
    if (auto* service = UpdaterService::Get()) service->Dismiss();
  }

  raw_ptr<LibraryTextButton> main_ = nullptr, close_ = nullptr;
  base::ScopedObservation<UpdaterService, UpdaterService::Observer> observation_{this};
};

BEGIN_METADATA(UpdateRow)
END_METADATA

}  // namespace

std::unique_ptr<views::View> CreateUpdateRow(BrowserWindowInterface*) { return std::make_unique<UpdateRow>(); }

}  // namespace crescent::updater

#else  // BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)

// No updater on other systems: the sidebar still takes a view, which is never visible.
namespace crescent::updater {

std::unique_ptr<views::View> CreateUpdateRow(BrowserWindowInterface*) {
  auto view = std::make_unique<views::View>();
  view->SetVisible(false);
  return view;
}

}  // namespace crescent::updater

#endif  // BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
