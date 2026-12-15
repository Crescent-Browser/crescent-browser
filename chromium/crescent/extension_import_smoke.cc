// Copyright 2026 Crescent Authors. MIT License.
#include <iostream>

#include "base/json/json_reader.h"
#include "crescent/extension_import_plan.h"

int main() {
  auto source = base::JSONReader::ReadDict(R"({"extensions":{"settings":{
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa":{"location":1,"from_webstore":true,"manifest":{"manifest_version":3,"name":"Enabled fixture","version":"1.0"}},
    "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb":{"location":1,"from_webstore":true,"disable_reasons":[1],"manifest":{"manifest_version":3,"name":"Disabled fixture","version":"2.0"}},
    "cccccccccccccccccccccccccccccccc":{"location":4,"manifest":{"manifest_version":3,"name":"Unpacked fixture","version":"1.0"}},
    "dddddddddddddddddddddddddddddddd":{"location":1,"from_webstore":true,"manifest":{"manifest_version":2,"name":"Legacy fixture","version":"1.0"}},
    "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee":{"location":5,"manifest":{"manifest_version":3,"name":"Browser component","version":"1.0"}},
    "ffffffffffffffffffffffffffffffff":{"location":1,"from_webstore":true,"blacklist_state":1,"manifest":{"manifest_version":3,"name":"Blocked fixture","version":"1.0"}},
    "gggggggggggggggggggggggggggggggg":{"location":1,"from_webstore":true,"manifest":{"manifest_version":1,"name":"Ancient fixture","version":"1.0"}}
  }}})",
                                           base::JSON_PARSE_RFC);
  if (!source)
    return 2;
  const auto untouched = source->Clone();
  const auto plan = crescent::PlanArcExtensions("profile-one", 156, *source);
  const auto other = crescent::PlanArcExtensions("profile-two", 156, *source);
  using Action = crescent::ExtensionRestoreAction;
  bool good = plan.error.empty() && plan.entries.size() == 6 &&
              other.entries.size() == plan.entries.size() &&
              *source == untouched;
  if (good) {
    good &= plan.entries[0].action == Action::kStoreReinstall &&
            plan.entries[0].enable_after_install &&
            !plan.entries[1].enable_after_install &&
            plan.entries[1].action == Action::kStoreReinstall &&
            plan.entries[2].action == Action::kReview &&
            // Manifest V2 from the Store: reinstall, keep running, and say the
            // Store may no longer have it.
            plan.entries[3].action == Action::kStoreReinstall &&
            plan.entries[3].manifest_v2 &&
            plan.entries[3].enable_after_install &&
            !plan.entries[3].reason.empty() &&
            !plan.entries[0].manifest_v2 &&
            plan.entries[4].action == Action::kReview &&
            !plan.entries[4].enable_after_install &&
            // Neither MV2 nor MV3.
            plan.entries[5].action == Action::kUnavailable;
    for (size_t i = 0; i < plan.entries.size(); ++i) {
      good &= plan.entries[i].profile_id == "profile-one" &&
              other.entries[i].profile_id == "profile-two";
    }
  }
  good &=
      !crescent::PlanArcExtensions("profile-one", 155, *source).error.empty();
  auto* entries = source->FindDict("extensions")->FindDict("settings");
  entries->Set("invalid-id", base::DictValue());
  const auto invalid = crescent::PlanArcExtensions("profile-one", 156, *source);
  good &= !invalid.error.empty() && invalid.entries.empty();
  if (good)
    std::cout << "EXTENSION_IMPORT_PLAN_PASS\n";
  else
    std::cerr << "Extension restore-plan invariants failed\n";
  return good ? 0 : 1;
}
