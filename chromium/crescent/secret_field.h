// Copyright 2026 Crescent Authors. MIT License.
// The field that takes a secret's value in Settings > Advanced > Secrets: a label and a plain text field of the password kind. Not the dialog's own password field
// (ui::DialogModelPasswordField): that one hands what was typed, unmasked, to accessibility as its group's value, and has a button that shows it.
#ifndef CRESCENT_SECRET_FIELD_H_
#define CRESCENT_SECRET_FIELD_H_

#include <memory>
#include <string>

namespace views {
class Textfield;
class View;
}  // namespace views

namespace crescent {

// `field` is set to the field itself, which the returned view owns: it takes the focus, and holds what was typed.
std::unique_ptr<views::View> MakeSecretField(const std::u16string& label, const std::u16string& accessible_name, views::Textfield** field);

}  // namespace crescent

#endif  // CRESCENT_SECRET_FIELD_H_
