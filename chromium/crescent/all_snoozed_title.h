// Copyright 2026 Crescent Authors. MIT License.
// The name of the command that opens the All Snoozed panel, in one place: the shortcut catalog (crescent/settings_shortcut_catalog.h, which the command bar and Settings read) and the policy
// (crescent/all_snoozed_policy.h, which all_snoozed_smoke checks the catalog against) both use it.
#pragma once

#include <string_view>

namespace crescent {

inline constexpr std::u16string_view kAllSnoozedCommandTitle = u"View All Snoozed";

}  // namespace crescent
