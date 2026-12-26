// Copyright 2026 Crescent Authors. MIT License.
#include <cmath>
#include <iostream>

#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "crescent/arc_import.h"

namespace {
bool Check(bool condition, const char* message) {
  if (!condition)
    std::cerr << message << '\n';
  return condition;
}
}  // namespace

// A parser check using the synthetic fixture. This executable creates no
// browser Profile and makes no network requests.
int main(int argc, char** argv) {
  base::CommandLine::Init(argc, argv);
  auto arguments = base::CommandLine::ForCurrentProcess()->GetArgs();
  if (arguments.size() > 1) {
    std::cerr << "Expected at most the synthetic arc-sidebar.json fixture path\n";
    return 2;
  }
  std::string text;
  // Without a path, the copy of the fixture this checkout carries.
  if (!base::ReadFileToString(arguments.empty() ? base::FilePath::FromUTF8Unsafe(CRESCENT_FIXTURES "/arc-sidebar.json")
                                                : base::FilePath(arguments[0]),
                              &text))
    return 2;
  auto value = base::JSONReader::Read(text, base::JSON_PARSE_RFC);
  if (!value || !value->is_dict())
    return 2;
  auto original = value->Clone();
  auto result = crescent::ImportArc(value->GetDict());
  bool good = Check(result.error.empty(), result.error.c_str()) &&
              Check(result.model.profiles.size() == 1 &&
                        result.model.spaces.size() == 1 &&
                        result.model.items.size() == 6,
                    "Synthetic sidebar counts differ") &&
              Check(result.model.Validate().empty(), "Invalid imported model");
  bool found_split = false;
  for (const auto& item : result.model.items) {
    if (item.kind == "split") {
      found_split = true;
      good &= Check(item.children.size() == 2 && item.ratios.size() == 2 &&
                        std::abs(item.ratios[0] - 0.3) < 0.001 &&
                        std::abs(item.ratios[1] - 0.7) < 0.001 &&
                        item.focused_child == item.children[1],
                    "Lost split order, ratios or focus");
    }
  }
  good &= Check(found_split, "Missing split") &&
          Check(*value == original, "Parser changed source tree");

  auto* containers =
      value->GetDict().FindDict("sidebar")->FindList("containers");
  auto& container = (*containers)[1].GetDict();
  auto* items = container.FindList("items");
  (*items)[0] = base::Value("wrong-id");
  good &= Check(!crescent::ImportArc(value->GetDict()).error.empty(),
                "Accepted inconsistent item identity");
  *value = original.Clone();
  containers = value->GetDict().FindDict("sidebar")->FindList("containers");
  auto* spaces = (*containers)[1].GetDict().FindList("spaces");
  (*spaces)[0] = base::Value("wrong-space");
  good &= Check(!crescent::ImportArc(value->GetDict()).error.empty(),
                "Accepted inconsistent Space identity");
  *value = original.Clone();
  containers = value->GetDict().FindDict("sidebar")->FindList("containers");
  items = (*containers)[1].GetDict().FindList("items");
  for (size_t i = 0; i < items->size(); i += 2) {
    if ((*items)[i].GetString() == "split") {
      (*items)[i + 1]
          .GetDict()
          .FindDict("data")
          ->FindDict("splitView")
          ->Set("focusItemID", "missing-pane");
    }
  }
  good &= Check(!crescent::ImportArc(value->GetDict()).error.empty(),
                "Accepted dangling split focus");
  *value = original.Clone();
  containers = value->GetDict().FindDict("sidebar")->FindList("containers");
  items = (*containers)[1].GetDict().FindList("items");
  for (size_t i = 0; i < items->size(); i += 2) {
    if ((*items)[i].GetString() == "folder") {
      auto* children = (*items)[i + 1].GetDict().FindList("childrenIds");
      (*children)[0] = base::Value("folder");
    }
  }
  good &= Check(!crescent::ImportArc(value->GetDict()).error.empty(),
                "Accepted a cyclic sidebar tree");
  good &= Check(
      result.source_profiles.size() == 1 &&
          result.source_profiles[0].source_directory_basename == "Default" &&
          result.source_profiles[0].profile_id == result.model.profiles[0].id,
      "Missing source-to-Crescent Profile mapping");
  *value = original.Clone();
  containers = value->GetDict().FindDict("sidebar")->FindList("containers");
  spaces = (*containers)[1].GetDict().FindList("spaces");
  base::DictValue directory;
  directory.Set("directoryBasename", "Profile 1");
  base::DictValue custom;
  custom.Set("_0", std::move(directory));
  base::DictValue profile;
  profile.Set("custom", std::move(custom));
  (*spaces)[1].GetDict().Set("profile", std::move(profile));
  const auto custom_profile = crescent::ImportArc(value->GetDict());
  good &=
      Check(custom_profile.error.empty() &&
                custom_profile.source_profiles.size() == 1 &&
                custom_profile.source_profiles[0].source_directory_basename ==
                    "Profile 1" &&
                custom_profile.source_profiles[0].profile_id ==
                    custom_profile.model.profiles[0].id,
            "Lost custom Profile mapping");
  (*spaces)[1]
      .GetDict()
      .FindDict("profile")
      ->FindDict("custom")
      ->FindDict("_0")
      ->Set("directoryBasename", "../outside");
  good &= Check(!crescent::ImportArc(value->GetDict()).error.empty(),
                "Accepted a source Profile directory traversal");
  if (good)
    std::cout << "CHROMIUM_IMPORT_PASS\n";
  return good ? 0 : 1;
}
