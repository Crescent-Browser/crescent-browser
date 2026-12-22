// Copyright 2026 Crescent Authors. MIT License.
// The page itself (v0.2 step 7, row 20; docs/plans/v0.2/themes-boosts-mods.md, B4) at chrome://crescent-page/<name> and at chrome://crescent-start/?page=<name>. Its
// content security policy loads nothing from the network, runs no inline script and frames one thing only: the file of an `html` section, served from
// chrome-untrusted://crescent-page-html/ into a frame that runs no script.
#ifndef CRESCENT_PAGES_UI_H_
#define CRESCENT_PAGES_UI_H_

#include <string>
#include <string_view>

#include "content/public/browser/web_ui_data_source.h"

namespace content {
class WebUI;
class WebUIConfigMap;
}  // namespace content

namespace crescent {

void RegisterPagesWebUIConfig(content::WebUIConfigMap& map);

// For the empty page's host (start_page_ui.cc), which also shows a page: whether this request is one of the page's files (or the page, at ?page=), and the answer.
// The answer to a path is the same for every Profile.
bool IsNamedPageRequest(const std::string& path);
void ServeNamedPageFile(const std::string& path, content::WebUIDataSource::GotDataCallback callback);
// The policy of the page, the handler that sends it its data and what its frames need. Theme variables are the caller's to add.
void SetUpNamedPage(content::WebUI* web_ui, content::WebUIDataSource* source);

}  // namespace crescent

#endif  // CRESCENT_PAGES_UI_H_
