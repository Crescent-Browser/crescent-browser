// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent {

enum class AddressKind { kEmpty, kBlocked, kURL, kSearch };

struct AddressDecision {
  AddressKind kind;
  std::optional<std::string> added_scheme;
  std::optional<std::string> target;
  bool lookup = false;
  bool exact_search = false;
  bool has_userinfo = false;
};

AddressDecision ClassifyAddressInput(std::string_view utf8);

// The character-independent safety gate for storing explicitly submitted searches.
// Lookup additionally demands 2–128 graphemes.
bool IsSafeSearchText(std::string_view utf8);

enum class AddressRowRole { kOpen, kSearch, kCompletion, kAction, kPlace, kRanked };

// Orders slots before Views assigns the actual candidates. The caller passes
// distinct, eligible completions and excludes reserved candidates from ranked.
std::vector<AddressRowRole> PlanAddressRows(const AddressDecision& intent,
                                           size_t max_rows,
                                           size_t completions,
                                           bool has_action,
                                           bool has_place,
                                           size_t ranked);

}  // namespace crescent
