// Copyright 2026 Crescent Authors. MIT License.
// The DevTools client a page session holds on each of its tabs (docs/plans/v0.2/cli-and-agents.md, section 4.6), in the browser's own process: no port, no
// pipe, no other client. What it may send and where it may attach are native/core/control/page_rules.h's: this only asks. Compiled into
// chrome/browser/ui/views/frame (patch 0014), macOS and Linux. UI thread.
#ifndef CRESCENT_PAGE_DEVTOOLS_CLIENT_H_
#define CRESCENT_PAGE_DEVTOOLS_CLIENT_H_

#include <stdint.h>

#include <string_view>

#include "base/containers/span.h"
#include "base/memory/scoped_refptr.h"
#include "base/values.h"
#include "content/public/browser/devtools_agent_host_client.h"
#include "content/public/browser/web_contents_observer.h"

class GURL;

namespace content {
class DevToolsAgentHost;
class NavigationHandle;
class WebContents;
}  // namespace content

namespace crescent {

// Whether a page session may attach to the page at this address: a web page that is not Crescent's account service or this computer's Hub. `webui` is the
// browser's own page.
bool MayScriptPage(const GURL& url, bool webui);

class PageDevToolsClient : public content::DevToolsAgentHostClient, public content::WebContentsObserver {
 public:
  // Attaches at once when the page may be attached to, else after a navigation that arrives at one that may.
  explicit PageDevToolsClient(content::WebContents* page);
  PageDevToolsClient(const PageDevToolsClient&) = delete;
  PageDevToolsClient& operator=(const PageDevToolsClient&) = delete;
  ~PageDevToolsClient() override;

  // Sends one protocol method. False, with nothing sent, for a method that is not on the list (page_rules.h) or with nothing attached.
  bool Send(std::string_view method, base::DictValue params);

  // content::DevToolsAgentHostClient:
  void DispatchProtocolMessage(content::DevToolsAgentHost* host, base::span<const uint8_t> message) override;
  void AgentHostClosed(content::DevToolsAgentHost* host) override;
  bool MayAttachToURL(const GURL& url, bool is_webui) override;
  bool IsTrusted() override;
  bool MayReadLocalFiles() override;
  bool MayWriteLocalFiles() override;
  bool AllowUnsafeOperations() override;

  // content::WebContentsObserver:
  void DidFinishNavigation(content::NavigationHandle* navigation) override;

 private:
  void Attach();

  scoped_refptr<content::DevToolsAgentHost> host_;  // null while not attached
  int last_id_ = 0;
};

}  // namespace crescent

#endif  // CRESCENT_PAGE_DEVTOOLS_CLIENT_H_
