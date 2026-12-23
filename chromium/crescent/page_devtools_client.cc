// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_devtools_client.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/values.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/phone_sync.h"
#include "native/core/control/capabilities.h"
#include "native/core/control/page_read.h"
#include "native/core/control/page_rules.h"
#include "url/gurl.h"

namespace crescent {

namespace {

// How deep a protocol reply is read: what is below is left out.
constexpr int kMaxReplyDepth = 60;

// A protocol value as the portable core has it. The core's JSON has no fractions, so a number that has one is rounded: the replies a script's reads hold
// have none that matter.
control::Json ToJson(const base::Value& value, int depth) {
  if (depth > kMaxReplyDepth) return control::Json();
  if (value.is_bool()) return control::Json(value.GetBool());
  if (value.is_int()) return control::Json(static_cast<int64_t>(value.GetInt()));
  if (value.is_double()) {
    const double number = value.GetDouble();
    if (!std::isfinite(number)) return control::Json();
    constexpr double kLargest = 9007199254740991.0;
    return control::Json(static_cast<int64_t>(std::llround(std::clamp(number, -kLargest, kLargest))));
  }
  if (value.is_string()) return control::Json(value.GetString());
  if (const base::DictValue* dict = value.GetIfDict()) {
    control::Json out = control::Json::MakeObject();
    for (const auto [key, item] : *dict) out.Set(std::string(key), ToJson(item, depth + 1));
    return out;
  }
  if (const base::ListValue* list = value.GetIfList()) {
    control::Json out = control::Json::MakeArray();
    for (const base::Value& item : *list) out.Push(ToJson(item, depth + 1));
    return out;
  }
  return control::Json();
}

control::Json ToJson(const base::DictValue& dict) {
  control::Json out = control::Json::MakeObject();
  for (const auto [key, item] : dict) out.Set(std::string(key), ToJson(item, 1));
  return out;
}

control::CdpReply GoneReply() {
  control::CdpReply reply;
  reply.gone = true;
  reply.error = "The tab is gone.";
  return reply;
}

control::CdpReply MovedReply() {
  control::CdpReply reply;
  reply.moved = true;
  reply.error = "The page has another document.";
  return reply;
}

}  // namespace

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

PageDevToolsClient::PageDevToolsClient(content::WebContents* page, base::RepeatingClosure new_document)
    : content::WebContentsObserver(page), new_document_(std::move(new_document)) {
  Attach();
}

PageDevToolsClient::~PageDevToolsClient() {
  if (host_) host_->DetachClient(this);
  AnswerAllGone();
}

void PageDevToolsClient::Deliver(base::WeakPtr<PageDevToolsClient> client, uint64_t read, Reply done, control::CdpReply reply) {
  if (!client) {
    reply = GoneReply();
  } else if (!client->reads_.contains(read)) {
    return;  // the read is over: nothing answers it
  }
  std::move(done).Run(std::move(reply));
}

void PageDevToolsClient::Post(uint64_t read, Reply done, control::CdpReply reply) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&PageDevToolsClient::Deliver, weak_.GetWeakPtr(), read, std::move(done), std::move(reply)));
}

void PageDevToolsClient::AnswerAllGone() {
  std::map<int, std::pair<uint64_t, Reply>> waiting;
  waiting.swap(waiting_);
  for (auto& [id, entry] : waiting) Post(entry.first, std::move(entry.second), GoneReply());
}

void PageDevToolsClient::Attach() {
  content::WebContents* const page = web_contents();
  if (host_ || !page || !MayScriptPage(page->GetLastCommittedURL(), page->GetWebUI() != nullptr)) return;
  scoped_refptr<content::DevToolsAgentHost> host = content::DevToolsAgentHost::GetOrCreateFor(page);
  if (host && host->AttachClient(this)) host_ = std::move(host);
}

uint64_t PageDevToolsClient::Open() {
  if (!host_ || !navigations_.empty()) return 0;
  reads_.emplace(++last_read_, document_);
  return last_read_;
}

void PageDevToolsClient::Close(uint64_t read) {
  reads_.erase(read);
  std::erase_if(waiting_, [read](const auto& item) { return item.second.first == read; });
}

void PageDevToolsClient::Send(uint64_t read, std::string_view method, const control::Json& params, Reply done) {
  const auto open = reads_.find(read);
  if (open == reads_.end() || !host_) return Post(read, std::move(done), GoneReply());
  // The page must be the document the read began on, and not on its way to another: else nothing is sent.
  if (open->second != document_ || !navigations_.empty()) return Post(read, std::move(done), MovedReply());
  std::string message;
  const int id = Message(method, params, &message);
  if (id == 0) {
    control::CdpReply refused;
    refused.error = "That could not be sent.";
    return Post(read, std::move(done), std::move(refused));
  }
  waiting_.emplace(id, std::make_pair(read, std::move(done)));
  host_->DispatchProtocolMessage(this, base::as_byte_span(message));
}

void PageDevToolsClient::LetGo(uint64_t read, std::string_view method, const control::Json& params) {
  const auto open = reads_.find(read);
  if (open == reads_.end() || !host_ || open->second != document_) return;
  std::string message;
  if (Message(method, params, &message) != 0) host_->DispatchProtocolMessage(this, base::as_byte_span(message));
}

int PageDevToolsClient::Message(std::string_view method, const control::Json& params, std::string* message) {
  std::string text;
  if (!control::IsAllowedPageCdpMethod(method) || !control::WriteJson(params, &text)) return 0;
  const int id = ++last_id_;
  // The method is one of the list's, which is plain ASCII: it needs no escaping.
  *message = "{\"id\":" + base::NumberToString(id) + ",\"method\":\"" + std::string(method) + "\",\"params\":" + text + "}";
  return id;
}

// The answer to a message sent, or an event. Nothing is done in this call: the host may be in the middle of its own send.
void PageDevToolsClient::DispatchProtocolMessage(content::DevToolsAgentHost*, base::span<const uint8_t> message) {
  // A message over the limit is not parsed: nothing in a page may make the browser build a tree of that size. The call it answers is told the page is too large to
  // read; an event of that size is dropped.
  if (message.size() > control::kMaxCdpMessage) {
    const std::string_view text = base::as_string_view(message);
    constexpr std::string_view kPrefix = "{\"id\":";
    if (!text.starts_with(kPrefix)) return;
    int id = 0;
    const std::string_view digits = text.substr(kPrefix.size(), 12);
    const size_t end = digits.find_first_not_of("0123456789");
    if (end == 0 || end == std::string_view::npos || !base::StringToInt(digits.substr(0, end), &id)) return;
    const auto found = waiting_.find(id);
    if (found == waiting_.end()) return;
    const uint64_t read = found->second.first;
    Reply done = std::move(found->second.second);
    waiting_.erase(found);
    control::CdpReply reply;
    reply.too_large = true;
    reply.error = "The page is too large to read.";
    return Post(read, std::move(done), std::move(reply));
  }
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(base::as_string_view(message), base::JSON_PARSE_RFC);
  if (!parsed) return;
  if (const std::optional<int> id = parsed->FindInt("id")) {
    const auto found = waiting_.find(*id);
    if (found == waiting_.end()) return;
    const uint64_t read = found->second.first;
    Reply done = std::move(found->second.second);
    waiting_.erase(found);
    control::CdpReply reply;
    if (const base::DictValue* error = parsed->FindDict("error")) {
      const std::string* text = error->FindString("message");
      reply.error = text ? *text : std::string("The page could not do that.");
    } else {
      reply.ok = true;
      if (const base::DictValue* result = parsed->FindDict("result")) reply.result = ToJson(*result);
    }
    return Post(read, std::move(done), std::move(reply));
  }
  // An event of the page is of no use to a read: none is listened to.
}

void PageDevToolsClient::AgentHostClosed(content::DevToolsAgentHost*) {
  host_ = nullptr;
  AnswerAllGone();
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

void PageDevToolsClient::DidStartNavigation(content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame() && !navigation->IsSameDocument()) navigations_.insert(navigation->GetNavigationId());
}

void PageDevToolsClient::DidFinishNavigation(content::NavigationHandle* navigation) {
  navigations_.erase(navigation->GetNavigationId());
  if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted()) Attach();
}

void PageDevToolsClient::DidOpenRequestedURL(content::WebContents*, content::RenderFrameHost*, const GURL&, const content::Referrer&, WindowOpenDisposition,
                                             ui::PageTransition, bool, bool) {
  ++opened_;
}

void PageDevToolsClient::PrimaryPageChanged(content::Page&) {
  // Another document: what a read was bound to is gone, and what it still waits for is answered as moved.
  ++document_;
  std::map<int, std::pair<uint64_t, Reply>> waiting;
  waiting.swap(waiting_);
  for (auto& [id, entry] : waiting) Post(entry.first, std::move(entry.second), MovedReply());
  if (new_document_) new_document_.Run();
}

}  // namespace crescent
