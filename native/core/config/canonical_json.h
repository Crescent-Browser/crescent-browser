// Copyright 2026 Crescent Authors. MIT License.
// Canonical JSON as protocol v2 writes it (packages/protocol/SPEC.md 2.1), from a config::Value: keys sorted bytewise, no spaces, UTF-8, integers only. The
// bytes are those of the sync core's writer (native/core/sync/json.h) and of packages/protocol/src/cjson.mjs; code_item_test.cc compares the first and the
// protocol's vectors. That writer cannot be used here: it throws, and this library is built without exceptions.
// Pure, C++20, standard library only.
#pragma once

#include <optional>
#include <string>

#include "native/core/config/toml.h"

namespace crescent::config {

// None for what canonical JSON cannot hold: a float or a date, a table key outside ^[A-Za-z0-9_.:-]{1,64}$, a string that is not valid UTF-8, an integer past
// +-(2^53-1) or anything nested deeper than 64 (the top-level value is depth 0).
std::optional<std::string> CanonicalJson(const Value& value);

}  // namespace crescent::config
