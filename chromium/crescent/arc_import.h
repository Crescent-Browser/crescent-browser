// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include "base/values.h"
#include "native/core/arc_import_result.h"

namespace crescent {

// Parses an already-read, caller-selected sidebar copy. No browser Profile,
// filesystem, extension, cookie or network service is accessed here.
ImportResult ImportArc(const base::DictValue& root);

}  // namespace crescent
