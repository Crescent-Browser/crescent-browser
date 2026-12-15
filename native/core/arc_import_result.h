#pragma once

#include "native/core/model.h"

namespace crescent {

struct SourceProfileMapping {
  std::string source_directory_basename;
  std::string profile_id;
};

// A staged, detached model. Callers must check error and perform their own
// transactional commit; parsing never opens or changes a browser Profile.
struct ImportResult {
  Model model;
  std::vector<SourceProfileMapping> source_profiles;
  std::vector<std::string> warnings;
  std::string error;
};

}  // namespace crescent
