// Copyright 2026 Crescent Authors. MIT License.
// The vector sections that need the Hub, pairing, transport and Recovery Kit (vectors_more.cc), and the reporting hooks they share.
#pragma once

#include <functional>
#include <string>

#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"

namespace crescent::sync::testing {

void Report(bool ok, const std::string& what);
void ReportFailure(const std::string& what);
void ReportThrows(const std::function<void()>& fn, const std::string& code, const std::string& what);
Json Vector(const std::string& name);
void Section(const std::string& name);

void RunMoreVectors(const Crypto& crypto);

}  // namespace crescent::sync::testing
