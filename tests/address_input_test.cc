// Copyright 2026 Crescent Authors. MIT License.
#include "chromium/crescent/address_input_policy.h"
#include "native/core/sync/json.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <unordered_set>

namespace {

using crescent::AddressKind;
using crescent::sync::Json;

const Json& Get(const Json& object, const std::string& key) {
  const auto* value = object.Get(key);
  if (!value) throw std::runtime_error("Missing fixture field: " + key);
  return *value;
}

AddressKind ParseKind(const Json& value) {
  if (!value.is_string()) throw std::runtime_error("Fixture kind must be a string");
  if (value.as_string() == "empty") return AddressKind::kEmpty;
  if (value.as_string() == "blocked") return AddressKind::kBlocked;
  if (value.as_string() == "url") return AddressKind::kURL;
  if (value.as_string() == "search") return AddressKind::kSearch;
  throw std::runtime_error("Unsupported fixture kind: " + value.as_string());
}

bool Matches(const std::optional<std::string>& actual, const Json& expected) {
  return actual ? expected.is_string() && *actual == expected.as_string() : expected.is_null();
}

void VerifyRows() {
  using Role = crescent::AddressRowRole;
  const auto address = crescent::ClassifyAddressInput("example.com");
  const auto words = crescent::ClassifyAddressInput("mapping routes");
  const auto blocked = crescent::ClassifyAddressInput("file:///example");
  if (crescent::PlanAddressRows(address, 3, 5, true, true, 3) !=
          std::vector{Role::kOpen, Role::kSearch, Role::kAction} ||
      crescent::PlanAddressRows(address, 7, 8, true, true, 3) !=
          std::vector{Role::kOpen, Role::kSearch, Role::kCompletion, Role::kCompletion,
                      Role::kCompletion, Role::kAction, Role::kPlace} ||
      crescent::PlanAddressRows(words, 5, 1, false, false, 9) !=
          std::vector{Role::kSearch, Role::kCompletion, Role::kRanked, Role::kRanked, Role::kRanked} ||
      !crescent::PlanAddressRows(blocked, 5, 1, true, true, 9).empty())
    throw std::runtime_error("Unexpected address row order or capacity");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 2) throw std::runtime_error("Pass the address-intent JSON fixture path");
    std::ifstream file(argv[1], std::ios::binary);
    if (!file) throw std::runtime_error("Address fixture could not be opened");
    const auto fixture = crescent::sync::ParseJson(
        {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()});
    if (!fixture.is_array() || fixture.items().size() < 60)
      throw std::runtime_error("Expected at least 60 address cases in an array");
    std::unordered_set<std::string> seen;
    size_t failures = 0;
    for (const Json& test : fixture.items()) {
      const auto& input = Get(test, "input");
      const auto& lookup = Get(test, "lookup");
      const auto& search = Get(test, "exactSearch");
      if (!input.is_string() || !lookup.is_bool() || !search.is_bool() ||
          !seen.insert(input.as_string()).second)
        throw std::runtime_error("Invalid or duplicate fixture input");
      const auto actual = crescent::ClassifyAddressInput(input.as_string());
      const auto* safe = test.Get("safe");
      const bool actual_safe = crescent::IsSafeSearchText(input.as_string());
      if (actual.kind != ParseKind(Get(test, "kind")) ||
          !Matches(actual.added_scheme, Get(test, "addedScheme")) ||
          !Matches(actual.target, Get(test, "target")) ||
          actual.lookup != lookup.as_bool() || actual.exact_search != search.as_bool() ||
          (safe && (!safe->is_bool() || actual_safe != safe->as_bool()))) {
        ++failures;
        std::cerr << crescent::sync::CanonicalJson(input) << ": got kind "
                  << static_cast<int>(actual.kind) << ", scheme " << actual.added_scheme.value_or("-")
                  << ", target " << actual.target.value_or("-") << ", lookup " << actual.lookup
                  << ", exact " << actual.exact_search << ", safe " << actual_safe << '\n';
      }
    }
    VerifyRows();
    std::cout << fixture.items().size() << " address cases, " << failures << " failed\n";
    return failures ? 1 : 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
