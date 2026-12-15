// Copyright 2026 Crescent Authors. MIT License.
// The Keep Loaded flag on a tab's WebContents. Header-only so that the
// performance manager's discard and freezing policies can read it without
// depending on the browser UI. Persisted with the tab's session data by
// chrome/browser/ui/tabs/crescent_stash.cc.
#ifndef CRESCENT_KEEP_LOADED_H_
#define CRESCENT_KEEP_LOADED_H_

#include <memory>

#include "base/supports_user_data.h"
#include "content/public/browser/web_contents.h"

namespace crescent {

// Session extra-data key: "1" when the tab is kept loaded.
inline constexpr char kKeepLoadedKey[] = "crescent.keep_loaded.v1";

namespace internal {
inline constexpr char kKeepLoadedDataKey[] = "crescent.keep_loaded";
}  // namespace internal

inline bool IsKeptLoaded(const content::WebContents* contents) {
  return contents && contents->GetUserData(internal::kKeepLoadedDataKey);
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
