// Copyright 2026 Crescent Authors. MIT License.
// Writes the fixed functions that run in a page (native/core/control/page_read.h) as one JSON object, name to source, for read_functions_test.js to run against
// a stub of a page.
#include <cstdio>
#include <string>

#include "native/core/control/page_act.h"
#include "native/core/control/page_read.h"
#include "native/core/sync/json.h"

int main() {
  crescent::control::Json all = crescent::control::Json::MakeObject();
  for (const crescent::control::ReadFunction& function : crescent::control::ReadFunctions()) all.Set(std::string(function.name), std::string(function.source));
  for (const crescent::control::ReadFunction& function : crescent::control::ActFunctions()) all.Set("act." + std::string(function.name), std::string(function.source));
  const std::string text = crescent::sync::CanonicalJson(all);
  std::fwrite(text.data(), 1, text.size(), stdout);
  std::fputc('\n', stdout);
  return 0;
}
