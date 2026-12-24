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
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/values.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/phone_sync.h"
#include "crescent/script_marks.h"
#include "crescent/tab_switcher.h"
#include "native/core/control/capabilities.h"
#include "native/core/control/page_read.h"
#include "native/core/control/page_rules.h"
#include "third_party/blink/public/common/frame/user_activation_state.h"
#include "third_party/blink/public/common/input/web_input_event.h"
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

// The method that runs a script's own text in the page.
constexpr std::string_view kEvaluate = "Runtime.evaluate";

// The method that takes a picture.
constexpr std::string_view kPicture = "Page.captureScreenshot";

// What a script gave back, as JSON on one line: its numbers whole, which ToJson's are not. Empty when it gave nothing that has a JSON form.
std::string ValueText(const base::DictValue& result) {
  const base::Value* const value = result.FindByDottedPath("result.value");
  return value ? base::WriteJsonWithOptions(*value, base::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION).value_or(std::string()) : std::string();
}

// The id an answer starts with, for one that is not parsed whole.
std::optional<int> LeadingId(std::string_view text) {
  constexpr std::string_view kPrefix = "{\"id\":";
  if (!text.starts_with(kPrefix)) return std::nullopt;
  const std::string_view digits = text.substr(kPrefix.size(), 12);
  const size_t end = digits.find_first_not_of("0123456789");
  int id = 0;
  if (end == 0 || end == std::string_view::npos || !base::StringToInt(digits.substr(0, end), &id)) return std::nullopt;
  return id;
}

int64_t InMs(base::TimeTicks time) { return (time - base::TimeTicks()).InMilliseconds(); }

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
    : content::WebContentsObserver(page), opening_(blink::kActivationLifespan.InMilliseconds()), new_document_(std::move(new_document)) {
  // What the person did here just before the script took the tab may still open something.
  if (const base::TimeTicks last = page->GetLastInteractionTimeTicks(); !last.is_null()) opening_.PersonActed(InMs(last));
  if (page->GetPrimaryMainFrame()->HasTransientUserActivation()) opening_.PersonActed(InMs(base::TimeTicks::Now()));
  Attach();
}

PageDevToolsClient::~PageDevToolsClient() {
  if (host_) host_->DetachClient(this);
  PictureLost();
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
  if (method == kEvaluate) evaluating_.insert(id);
  if (method == kPicture) PictureSent(id, params);
  InputSent(method, params);
  host_->DispatchProtocolMessage(this, base::as_byte_span(message));
}

void PageDevToolsClient::LetGo(uint64_t read, std::string_view method, const control::Json& params) {
  const auto open = reads_.find(read);
  if (open == reads_.end() || !host_ || open->second != document_) return;
  std::string message;
  if (Message(method, params, &message) == 0) return;
  InputSent(method, params);
  host_->DispatchProtocolMessage(this, base::as_byte_span(message));
}

void PageDevToolsClient::InputSent(std::string_view method, const control::Json& params) {
  const int64_t now = InMs(base::TimeTicks::Now());
  opening_.ScriptSends(method, params, now);
  // A button the person holds may be let go in the page, with a click, long after it went down.
  if (method.starts_with("Input.") && IsPointerHeld()) opening_.PersonActed(now);
}

bool PageDevToolsClient::OpensForScript() { return opening_.OpensForScript(InMs(base::TimeTicks::Now())); }

int PageDevToolsClient::Message(std::string_view method, const control::Json& params, std::string* message) {
  std::string text;
  if (!control::IsAllowedPageCdpMethod(method) || !control::WriteJson(params, &text)) return 0;
  // A script's own text runs in the context of a throwaway session that goes on, and in no other, whatever was asked for: a page never changes its context.
  if (method == kEvaluate && (!web_contents() || ScriptContextPlace(web_contents()->GetBrowserContext()).empty())) return 0;
  if (method == kPicture && picture_) return 0;
  const int id = ++last_id_;
  // The method is one of the list's, which is plain ASCII: it needs no escaping.
  *message = "{\"id\":" + base::NumberToString(id) + ",\"method\":\"" + std::string(method) + "\",\"params\":" + text + "}";
  return id;
}

// The answer to a message sent, or an event. Nothing is done in this call: the host may be in the middle of its own send.
void PageDevToolsClient::DispatchProtocolMessage(content::DevToolsAgentHost*, base::span<const uint8_t> message) {
  // A message over the limit is not parsed: nothing in a page may make the browser build a tree of that size. The call it answers is told the page is too large to
  // read; an event of that size is dropped.
  // A picture is larger than a page is let be, has a limit of its own, and is made by the browser.
  const std::optional<int> leading = LeadingId(base::as_string_view(message));
  const bool picture = leading && PictureAnswered(*leading);
  if (message.size() > (picture ? control::kMaxCdpPicture : control::kMaxCdpMessage)) {
    control::CdpReply reply;
    reply.too_large = true;
    reply.error = "The page is too large to read.";
    return AnswerUnread(base::as_string_view(message), std::move(reply));
  }
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(base::as_string_view(message), base::JSON_PARSE_RFC);
  if (!parsed) {
    // Nested deeper than is read, or text that is no Unicode: the call is answered, and not left to wait.
    control::CdpReply reply;
    reply.error = "What the page answered cannot be read.";
    return AnswerUnread(base::as_string_view(message), std::move(reply));
  }
  if (const std::optional<int> id = parsed->FindInt("id")) {
    const bool evaluated = evaluating_.erase(*id) > 0;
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
      if (const base::DictValue* result = parsed->FindDict("result")) {
        reply.result = ToJson(*result);
        if (std::string value = evaluated ? ValueText(*result) : std::string(); !value.empty()) reply.result.Set("resultJson", std::move(value));
      }
    }
    return Post(read, std::move(done), std::move(reply));
  }
  // An event of the page is of no use to a read: none is listened to.
}

void PageDevToolsClient::PictureSent(int id, const control::Json& params) {
  picture_ = Picture();
  picture_->id = id;
  picture_->resized = params.is_object() && params.Has("clip");
  content::RenderWidgetHostView* const view = web_contents() ? web_contents()->GetRenderWidgetHostView() : nullptr;
  if (!view) return;
  picture_->frame = web_contents()->GetPrimaryMainFrame()->GetGlobalId();
  picture_->view_size = view->GetViewBounds().size();
}

bool PageDevToolsClient::PictureAnswered(int id) {
  if (!picture_ || picture_->id != id) return false;
  picture_.reset();
  return true;
}

void PageDevToolsClient::PictureLost() {
  if (!picture_) return;
  const Picture lost = *picture_;
  picture_.reset();
  content::WebContents* const page = web_contents();
  if (!lost.resized || !page || page->IsBeingDestroyed()) return;
  // As Crescent's own capture of a whole page does (page_capture.cc, RestoreAndGiveUp): the view that was made larger, which may be in the back/forward cache by
  // now, and the page settings without the capture's.
  content::RenderFrameHost* const frame = content::RenderFrameHost::FromID(lost.frame);
  if (content::RenderWidgetHostView* const view = frame ? frame->GetView() : nullptr) view->SetSize(lost.view_size);
  page->NotifyPreferencesChanged();
}

void PageDevToolsClient::AnswerUnread(std::string_view message, control::CdpReply reply) {
  const std::optional<int> id = LeadingId(message);
  const auto found = id ? waiting_.find(*id) : waiting_.end();
  if (found == waiting_.end()) return;
  const uint64_t read = found->second.first;
  Reply done = std::move(found->second.second);
  waiting_.erase(found);
  evaluating_.erase(*id);
  Post(read, std::move(done), std::move(reply));
}

void PageDevToolsClient::AgentHostClosed(content::DevToolsAgentHost*) {
  host_ = nullptr;
  PictureLost();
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

void PageDevToolsClient::DidGetUserInteraction(const blink::WebInputEvent& event) {
  // A scroll gives no activation, and one that a script's own wheel made does not say so.
  if (event.GetType() == blink::WebInputEvent::Type::kGestureScrollBegin) return;
  opening_.InputHeard((event.GetModifiers() & blink::WebInputEvent::kFromDebugger) != 0, InMs(base::TimeTicks::Now()));
}

void PageDevToolsClient::FrameReceivedUserActivation(content::RenderFrameHost* frame) {
  // Told for the frame and for each one it is in, so the main frame hears of every activation of the page once.
  if (!frame->IsInPrimaryMainFrame()) return;
  const int64_t now = InMs(base::TimeTicks::Now());
  opening_.Activated(now);
  // As in InputSent: a slow page can answer long after the input was sent, and the button is still the person's.
  if (IsPointerHeld()) opening_.PersonActed(now);
}

void PageDevToolsClient::PrimaryPageChanged(content::Page&) {
  // Another document: what a read was bound to is gone, and what it still waits for is answered as moved.
  ++document_;
  opening_.NewDocument();
  PictureLost();
  std::map<int, std::pair<uint64_t, Reply>> waiting;
  waiting.swap(waiting_);
  for (auto& [id, entry] : waiting) Post(entry.first, std::move(entry.second), MovedReply());
  if (new_document_) new_document_.Run();
}

}  // namespace crescent
