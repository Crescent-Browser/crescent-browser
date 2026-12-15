// Copyright 2026 Crescent Authors. MIT License.
#include "AddressIntentBridge.h"

#include "../../../chromium/crescent/address_input_policy.h"

#include <cstdlib>
#include <cstring>

CrescentAddressDecision CrescentClassifyAddress(const char *utf8, size_t length) {
  const auto value = crescent::ClassifyAddressInput(std::string_view(utf8, length));
  CrescentAddressKind kind = CrescentAddressBlocked;
  switch (value.kind) {
    case crescent::AddressKind::kEmpty: kind = CrescentAddressEmpty; break;
    case crescent::AddressKind::kBlocked: break;
    case crescent::AddressKind::kURL: kind = CrescentAddressURL; break;
    case crescent::AddressKind::kSearch: kind = CrescentAddressSearch; break;
  }
  return {kind, value.target ? strdup(value.target->c_str()) : nullptr,
          value.added_scheme.has_value(), value.lookup, value.exact_search, value.has_userinfo};
}

void CrescentFreeAddressDecision(CrescentAddressDecision decision) {
  std::free(decision.target);
}

bool CrescentIsSafeSearchText(const char *utf8, size_t length) {
  return crescent::IsSafeSearchText(std::string_view(utf8, length));
}
