// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_devtools_client.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/json/json_writer.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/phone_sync.h"
#include "native/core/control/capabilities.h"
#include "native/core/control/page_rules.h"
#include "url/gurl.h"

namespace crescent {

bool MayScriptPage(const GURL& url, bool webui) {
  std::vector<std::string> origins;
  for (const char* origin : {cloud::kProductionAccountsOrigin, cloud::kDevelopmentAccountsOrigin}) {
    if (const std::optional<std::string> written = control::NormalizeSite(origin)) origins.push_back(*written);
  }
  control::PageRefusals refused;
  refused.origins = origins;
  const phone_sync::View hub = phone_sync::PhoneSync::Get()->view();
  if (hub.kind == phone_sync::View::Kind::kOn) refused.hub_port = hub.port;
  return control::MayAttachToPage(url.spec(), webui, refused);
}

PageDevToolsClient::PageDevToolsClient(content::WebContents* page) : content::WebContentsObserver(page) {
  Attach();
}

PageDevToolsClient::~PageDevToolsClient() {
  if (host_) host_->DetachClient(this);
}

void PageDevToolsClient::Attach() {
  content::WebContents* const page = web_contents();
  if (host_ || !page || !MayScriptPage(page->GetLastCommittedURL(), page->GetWebUI() != nullptr)) return;
  scoped_refptr<content::DevToolsAgentHost> host = content::DevToolsAgentHost::GetOrCreateFor(page);
  if (host && host->AttachClient(this)) host_ = std::move(host);
}

bool PageDevToolsClient::Send(std::string_view method, base::DictValue params) {
  if (!control::IsAllowedPageCdpMethod(method) || !host_) return false;
  base::DictValue message;
  message.Set("id", ++last_id_);
  message.Set("method", method);
  message.Set("params", std::move(params));
  const std::optional<std::string> json = base::WriteJson(message);
  if (!json) return false;
  host_->DispatchProtocolMessage(this, base::as_byte_span(*json));
  return true;
}

// No method is sent yet, so nothing comes back that anything reads.
void PageDevToolsClient::DispatchProtocolMessage(content::DevToolsAgentHost*, base::span<const uint8_t>) {}

void PageDevToolsClient::AgentHostClosed(content::DevToolsAgentHost*) {
  host_ = nullptr;
}

bool PageDevToolsClient::MayAttachToURL(const GURL& url, bool is_webui) {
  return MayScriptPage(url, is_webui);
}

bool PageDevToolsClient::IsTrusted() {
  return false;
}

bool PageDevToolsClient::MayReadLocalFiles() {
  return false;
}

bool PageDevToolsClient::MayWriteLocalFiles() {
  return false;
}

bool PageDevToolsClient::AllowUnsafeOperations() {
  return false;
}

void PageDevToolsClient::DidFinishNavigation(content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted()) Attach();
}

}  // namespace crescent
