// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/secret_field.h"

#include <utility>

#include "ui/base/ime/text_input_type.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/layout/layout_provider.h"
#include "ui/views/view.h"

namespace crescent {

std::unique_ptr<views::View> MakeSecretField(const std::u16string& label, const std::u16string& accessible_name, views::Textfield** field) {
  auto row = std::make_unique<views::BoxLayoutView>();
  row->SetBetweenChildSpacing(views::LayoutProvider::Get()->GetDistanceMetric(views::DISTANCE_RELATED_CONTROL_HORIZONTAL));
  row->AddChildView(std::make_unique<views::Label>(label));
  auto text = std::make_unique<views::Textfield>();
  // Before there is any text, so that none was ever given out unmasked.
  text->SetTextInputType(ui::TEXT_INPUT_TYPE_PASSWORD);
  text->GetViewAccessibility().SetName(accessible_name);
  *field = row->AddChildView(std::move(text));
  row->SetFlexForView(*field, 1);
  return row;
}

}  // namespace crescent
