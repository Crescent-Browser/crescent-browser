// Copyright 2026 Crescent Authors. MIT License.
// The Keep Loaded flag on a tab's WebContents. Header-only so that the
// performance manager's discard and freezing policies can read it without
// depending on the browser UI. Persisted with the tab's session data by
// chrome/browser/ui/tabs/crescent_stash.cc.
//
// A tab is kept loaded by the person (the menu) or by a rule of rules.toml
// (crescent/rules_browser.h). A rule's flag is never saved or copied with the
// tab: whatever saves the flag asks IsKeptLoadedByPerson.
#ifndef CRESCENT_KEEP_LOADED_H_
#define CRESCENT_KEEP_LOADED_H_

#include <memory>
#include <string>
#include <utility>

#include "base/supports_user_data.h"
#include "content/public/browser/web_contents.h"

namespace crescent {

// Session extra-data key: "1" when the tab is kept loaded.
inline constexpr char kKeepLoadedKey[] = "crescent.keep_loaded.v1";

namespace internal {
inline constexpr char kKeepLoadedDataKey[] = "crescent.keep_loaded";
inline constexpr char kKeepLoadedRuleDataKey[] = "crescent.keep_loaded.rule";

struct KeepLoadedRule : base::SupportsUserData::Data {
  explicit KeepLoadedRule(std::string rule);
  ~KeepLoadedRule() override;
  std::string id;
};
inline KeepLoadedRule::KeepLoadedRule(std::string rule) : id(std::move(rule)) {}
inline KeepLoadedRule::~KeepLoadedRule() = default;
}  // namespace internal

inline bool IsKeptLoadedByPerson(const content::WebContents* contents) {
  return contents && contents->GetUserData(internal::kKeepLoadedDataKey);
}

// The id of the rule that keeps the tab loaded; empty when none does.
inline std::string KeptLoadedRule(const content::WebContents* contents) {
  const auto* data = contents ? static_cast<const internal::KeepLoadedRule*>(contents->GetUserData(internal::kKeepLoadedRuleDataKey)) : nullptr;
  return data ? data->id : std::string();
}

// Kept loaded by either: what the discard and freezing policies ask.
inline bool IsKeptLoaded(const content::WebContents* contents) {
  return IsKeptLoadedByPerson(contents) || (contents && contents->GetUserData(internal::kKeepLoadedRuleDataKey));
}

inline void SetKeptByRuleFlag(content::WebContents* contents, const std::string& rule) {
  if (!contents) return;
  if (rule.empty()) {
    contents->RemoveUserData(internal::kKeepLoadedRuleDataKey);
  } else {
    contents->SetUserData(internal::kKeepLoadedRuleDataKey, std::make_unique<internal::KeepLoadedRule>(rule));
  }
}

inline void SetKeptLoadedFlag(content::WebContents* contents, bool kept) {
  if (!contents) return;
  if (kept) {
    contents->SetUserData(internal::kKeepLoadedDataKey,
                          std::make_unique<base::SupportsUserData::Data>());
  } else {
    contents->RemoveUserData(internal::kKeepLoadedDataKey);
  }
}

}  // namespace crescent

#endif  // CRESCENT_KEEP_LOADED_H_
