// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_api.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "crescent/mod_api_gate.h"
#include "crescent/superboost_service.h"
#include "extensions/browser/extension_api_frame_id_map.h"

namespace extensions {

ExtensionFunction::ResponseAction CrescentBoostsCallFunction::Run() {
  // The user script world, documentId, method, args.
  const base::ListValue& call = args();
  EXTENSION_FUNCTION_VALIDATE(call.size() == 4 && call[0].is_string() && call[1].is_string() && call[2].is_string() && call[3].is_list());
  content::RenderFrameHost* frame =
      ExtensionApiFrameIdMap::Get()->GetRenderFrameHostByDocumentId(ExtensionApiFrameIdMap::DocumentIdFromString(call[1].GetString()));
  // A service is a regular Profile's, and answers only for a frame of that Profile.
  crescent::SuperBoostService* service = crescent::SuperBoostService::Get(Profile::FromBrowserContext(browser_context()));
  std::optional<std::vector<std::string>> permissions;
  if (service && frame) permissions = service->PermissionsFor(frame, call[0].GetString());
  if (!permissions && service && service->WorldIsOld(call[0].GetString())) {
    return RespondNow(Error("NOT_AVAILABLE: this page runs an earlier version of the boost's script. Reload the page."));
  }
  content::WebContents* page = permissions ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  crescent::ModApiResult result = crescent::ModApiGate::RunForBoost(this, std::move(permissions), page, call[2].GetString(), call[3].GetList());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

}  // namespace extensions
