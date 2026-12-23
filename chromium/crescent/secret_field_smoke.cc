// Copyright 2026 Crescent Authors. MIT License.
// What accessibility is told of the field that takes a secret's value (crescent/secret_field.h) while one is typed: a named, protected text field with as many dots as there
// are characters, and the value nowhere, neither in the field nor in what is around it. No window is opened.
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/i18n/icu_util.h"
#include "base/path_service.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/scoped_feature_list.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "crescent/secret_field.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_node_data.h"
#include "ui/accessibility/platform/ax_platform_for_test.h"
#include "ui/base/ime/text_input_client.h"
#include "ui/base/ime/text_input_type.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/base/ui_base_paths.h"
#include "ui/gfx/render_text.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/layout/layout_provider.h"
#include "ui/views/view.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cerr << "FAIL " << what << "\n";
}

// `view` and everything in it.
void Collect(const views::View* view, std::vector<const views::View*>* all) {
  all->push_back(view);
  for (const views::View* child : view->children()) Collect(child, all);
}

ui::AXNodeData Told(const views::View* view) {
  ui::AXNodeData data;
  view->GetViewAccessibility().GetAccessibleNodeData(&data);
  return data;
}

void TheFieldTellsNoValue() {
  const std::u16string typed = u"made-up value 71";
  views::Textfield* field = nullptr;
  const std::unique_ptr<views::View> row = crescent::MakeSecretField(u"Value", u"Value of the secret", &field);
  Check(field && field->parent() == row.get(), "the field is in the row");
  if (!field) return;
  Check(field->GetTextInputType() == ui::TEXT_INPUT_TYPE_PASSWORD, "it is a password field from the start");
  // Typed one after another: what is told after each is looked at, not only at the end.
  for (size_t i = 0; i < typed.size(); ++i) {
    field->InsertText(typed.substr(i, 1), ui::TextInputClient::InsertTextCursorBehavior::kMoveCursorAfterText);
    const std::u16string so_far = typed.substr(0, i + 1);
    Check(field->GetText() == so_far, "it holds what was typed");
    const ui::AXNodeData told = Told(field);
    Check(told.role == ax::mojom::Role::kTextField, "it is told as a text field");
    Check(told.GetString16Attribute(ax::mojom::StringAttribute::kName) == u"Value of the secret", "with its name");
    Check(told.HasState(ax::mojom::State::kProtected), "as one whose text is not to be read out");
    Check(told.GetString16Attribute(ax::mojom::StringAttribute::kValue) == std::u16string(i + 1, gfx::RenderText::kPasswordReplacementChar), "with a dot for each character");
  }
  std::vector<const views::View*> all;
  Collect(row.get(), &all);
  Check(all.size() >= 3, "the row, its label and the field were looked at");
  for (const views::View* view : all) {
    const ui::AXNodeData told = Told(view);
    Check(told.ToString().find(base::UTF16ToUTF8(typed)) == std::string::npos, "nothing in the row tells the value");
    Check(told.role != ax::mojom::Role::kButton && told.role != ax::mojom::Role::kToggleButton, "and there is no button that shows it");
  }
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  Check(base::i18n::InitializeICU(), "ICU starts");
  base::test::ScopedFeatureList features;
  features.Init();
  base::test::TaskEnvironment environment(base::test::TaskEnvironment::MainThreadType::UI);
  ui::RegisterPathProvider();
  base::FilePath pak;
  Check(base::PathService::Get(ui::UI_TEST_PAK, &pak), "the test's resources are there");
  ui::ResourceBundle::InitSharedInstanceWithPakPath(pak);
  ui::AXPlatformForTest accessibility;
  {
    views::LayoutProvider layout;
    TheFieldTellsNoValue();
  }
  ui::ResourceBundle::CleanupSharedInstance();
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
