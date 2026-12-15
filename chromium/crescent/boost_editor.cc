// Copyright 2026 Crescent Authors. MIT License.
// A Boost's editor (crescent/boost_editor.h).
#include "crescent/boost_editor.h"

#include <memory>
#include <vector>

#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_service.h"
#include "crescent/boost_policy.h"
#include "crescent/boost_store.h"
#include "crescent/peek.h"
#include "ui/views/view.h"
#include "url/gurl.h"

namespace crescent {

bool OpenBoostEditor(BrowserWindowInterface* browser, const std::string& id) {
  if (!browser) return false;
  const std::vector<boost::Boost> list = boost::ReadBoosts(browser->GetProfile()->GetPrefs());
  const boost::Boost* found = boost::FindBoost(list, id);
  if (!found) return false;
  return OpenPeekWithPanel(browser, GURL("https://" + found->host + "/"), base::BindOnce([](PeekPanelHooks) { return std::make_unique<views::View>(); }));
}

}  // namespace crescent
