#pragma once
#include "native/core/model.h"
#include <set>

namespace crescent {
// Snapshot before Model::Close mutates/removes the tree. Pinned containers keep
// their model records but must unload their descendant browser views as well.
inline std::vector<std::string> SubtreeViewIds(Model& model,
                                               const std::string& root) {
  std::vector<std::string> result, pending{root};
  std::set<std::string> visited;
  while (!pending.empty()) {
    auto id = pending.back();
    pending.pop_back();
    if (!visited.insert(id).second)
      continue;
    if (auto* item = model.FindItem(id)) {
      result.push_back(id);
      pending.insert(pending.end(), item->children.begin(), item->children.end());
    }
  }
  return result;
}

// A Profile context or BrowserView may still be initializing. The model retains
// the requested URL; ContextReady/OnAfterCreated deliver it when ready.
template <class View>
bool NavigateReadyView(View view, const std::string& url) {
  if (!view)
    return false;
  auto browser = view->GetBrowser();
  if (!browser)
    return false;
  browser->GetMainFrame()->LoadURL(url);
  return true;
}
}  // namespace crescent
