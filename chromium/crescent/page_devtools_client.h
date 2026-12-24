// Copyright 2026 Crescent Authors. MIT License.
// The DevTools client a page session holds on each of its tabs (docs/plans/v0.2/cli-and-agents.md, section 4.6), in the browser's own process: no port, no
// pipe, no other client. What it may send and where it may attach are native/core/control/page_rules.h's: this only asks. It matches each reply to the
// message it answers, always from a task of its own, never during a call; and it says when the tab has another document, so that the refs of the last
// snapshot end. A read is opened on the tab's committed main-frame document, and a message is sent for it only while that is still the document and no
// navigation to another is under way. Compiled into chrome/browser/ui/views/frame (patch 0014), macOS and Linux. UI thread.
#ifndef CRESCENT_PAGE_DEVTOOLS_CLIENT_H_
#define CRESCENT_PAGE_DEVTOOLS_CLIENT_H_

#include <stdint.h>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "content/public/browser/devtools_agent_host_client.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/web_contents_observer.h"
#include "native/core/control/page_reader.h"
#include "native/core/control/script_opening.h"
#include "ui/gfx/geometry/size.h"

class GURL;

namespace content {
class DevToolsAgentHost;
class NavigationHandle;
class Page;
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace blink {
class WebInputEvent;
}

namespace crescent {

// Whether a page session may attach to the page at this address: a web page that is not Crescent's account service or this computer's Hub. `webui` is the
// browser's own page.
bool MayScriptPage(const GURL& url, bool webui);

class PageDevToolsClient : public content::DevToolsAgentHostClient, public content::WebContentsObserver {
 public:
  using Reply = base::OnceCallback<void(control::CdpReply)>;

  // Attaches at once when the page may be attached to, else after a navigation that arrives at one that may. `new_document` runs whenever the tab's main
  // frame has another document (a navigation that committed, a page restored from the cache).
  PageDevToolsClient(content::WebContents* page, base::RepeatingClosure new_document);
  PageDevToolsClient(const PageDevToolsClient&) = delete;
  PageDevToolsClient& operator=(const PageDevToolsClient&) = delete;
  ~PageDevToolsClient() override;

  // Binds a read to the main frame's committed document, as it is now. 0 when nothing is attached, or a navigation to another document is under way in the
  // primary main frame.
  uint64_t Open();
  // Sends one protocol method, with these parameters, for a read. `Runtime.evaluate` is sent only to a page of a throwaway session (script_marks.h): to any other
  // it is as if it were not on the list. `done` runs once, from a task of its own, with what the page answered; or, with nothing sent,
  // when the method is not on the list (page_rules.h), when the tab has another document than the read's or is going to one (`moved`), or when nothing is
  // attached or the read is not open (then the tab is gone). `Page.captureScreenshot` is sent once at a time: not before the last one was answered, also when the
  // read that asked for it has ended.
  void Send(uint64_t read, std::string_view method, const control::Json& params, Reply done);
  // The read is over: what it still waits for is dropped at once, and nothing answers it later.
  void Close(uint64_t read);
  // Sends what lets go of a button or a key (control::CdpPort::LetGo): while the read's document is still the committed one, also with a navigation under way.
  // Nothing hears the answer.
  void LetGo(uint64_t read, std::string_view method, const control::Json& params);
  // What an act is told of the tab (control::ActEffects): whether the primary main frame is on its way to another document, and how many tabs and windows the
  // page has opened so far.
  bool navigating() const { return !navigations_.empty(); }
  uint64_t opened() const { return opened_; }
  // The page opens a tab, with the activation it has now, which this spends. True when what this client sent gave it that, and the person did nothing in the page
  // while it lasted (control::ScriptOpening).
  bool OpensForScript();

  // content::DevToolsAgentHostClient:
  void DispatchProtocolMessage(content::DevToolsAgentHost* host, base::span<const uint8_t> message) override;
  void AgentHostClosed(content::DevToolsAgentHost* host) override;
  bool MayAttachToURL(const GURL& url, bool is_webui) override;
  bool IsTrusted() override;
  bool MayReadLocalFiles() override;
  bool MayWriteLocalFiles() override;
  bool AllowUnsafeOperations() override;

  // content::WebContentsObserver:
  void DidStartNavigation(content::NavigationHandle* navigation) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void PrimaryPageChanged(content::Page& page) override;
  void DidGetUserInteraction(const blink::WebInputEvent& event) override;
  void FrameReceivedUserActivation(content::RenderFrameHost* frame) override;
  void DidOpenRequestedURL(content::WebContents* new_contents,
                           content::RenderFrameHost* source_render_frame_host,
                           const GURL& url,
                           const content::Referrer& referrer,
                           WindowOpenDisposition disposition,
                           ui::PageTransition transition,
                           bool started_from_context_menu,
                           bool renderer_initiated) override;

 private:
  void Attach();
  // Writes one message of the fixed list. Its id, or 0 when the method is not on the list.
  int Message(std::string_view method, const control::Json& params, std::string* message);
  // Notes input that is about to be sent.
  void InputSent(std::string_view method, const control::Json& params);
  // Everything that waits for an answer gets "the tab is gone".
  void AnswerAllGone();
  // Notes the picture being taken, and that it was answered: Chromium gives the page its size back as it answers.
  void PictureSent(int id, const control::Json& params);
  bool PictureAnswered(int id);
  // The page of a picture that will not be answered gets back the size and the settings that taking all of it had changed.
  void PictureLost();
  // Answers the call that `message`, which was not parsed, is the answer to.
  void AnswerUnread(std::string_view message, control::CdpReply reply);
  // Posts the answer of a message to the read that sent it, unless the read was closed by then, or is gone with the client.
  static void Deliver(base::WeakPtr<PageDevToolsClient> client, uint64_t read, Reply done, control::CdpReply reply);
  void Post(uint64_t read, Reply done, control::CdpReply reply);

  scoped_refptr<content::DevToolsAgentHost> host_;  // null while not attached
  int last_id_ = 0;
  std::map<int, std::pair<uint64_t, Reply>> waiting_;  // by message: the read that sent it, and where its answer goes
  std::set<int> evaluating_;             // the messages that run a script's own text
  // A picture that was asked for and not answered.
  struct Picture {
    int id = 0;
    bool resized = false;                   // it is of the whole page, for which Chromium makes the page's view as large
    content::GlobalRenderFrameHostId frame;
    gfx::Size view_size;                    // before that
  };
  std::optional<Picture> picture_;
  uint64_t document_ = 1;                // the committed main-frame document: another one each time the primary page changes
  std::set<int64_t> navigations_;        // the navigations to another document that began in the primary main frame and have not ended
  uint64_t last_read_ = 0;
  uint64_t opened_ = 0;                  // the tabs and windows the page opened
  control::ScriptOpening opening_;       // whose click opens the next one
  std::map<uint64_t, uint64_t> reads_;   // the open reads, and the document each is bound to
  base::RepeatingClosure new_document_;
  base::WeakPtrFactory<PageDevToolsClient> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_PAGE_DEVTOOLS_CLIENT_H_
