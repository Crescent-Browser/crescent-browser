// Copyright 2026 Crescent Authors. MIT License.
// A local quote and standard text-fragment link. No text is uploaded.
#include "base/functional/callback_helpers.h"
#include "crescent/workspace_commands.h"
#include "crescent/link_copy.h"
#include "crescent/page_bar.h"
#include "crescent/settings_features.h"
#include "crescent/sidebar_commands.h"
#include "base/functional/bind.h"
#include "base/callback_list.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/timer/timer.h"
#include "chrome/browser/enterprise/data_protection/data_protection_clipboard_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/shared_highlighting/core/common/fragment_directives_utils.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "services/service_manager/public/cpp/interface_provider.h"
#include "third_party/blink/public/mojom/link_to_text/link_to_text.mojom.h"
#include "ui/base/class_property.h"
#include "ui/views/view.h"

namespace {
// Keep selection with its document, including tab switches and BFCache. A
// new document cannot inherit old text even when Chromium reuses its frame.
class QuoteSelectionDocument
    : public content::DocumentUserData<QuoteSelectionDocument> {
 public:
  std::u16string text;
 private:
  explicit QuoteSelectionDocument(content::RenderFrameHost* frame)
      : content::DocumentUserData<QuoteSelectionDocument>(frame) {}
  friend class content::DocumentUserData<QuoteSelectionDocument>;
  DOCUMENT_USER_DATA_KEY_DECL();
};
DOCUMENT_USER_DATA_KEY_IMPL(QuoteSelectionDocument);

// This observer stays attached while the tab is in the background or moves
// between windows. Consume the browser's password-filtered notification,
// rather than reading surrounding text from the platform input cache.
class QuoteSelectionTracker : public content::WebContentsObserver,
    public content::WebContentsUserData<QuoteSelectionTracker> {
 public:
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed) {
    return changes_.Add(std::move(changed));
  }
  std::u16string Read() const {
    auto* frame = web_contents()->GetPrimaryMainFrame();
    const auto* data = frame && frame->IsRenderFrameLive()
        ? QuoteSelectionDocument::GetForCurrentDocument(frame) : nullptr;
    return data ? data->text : std::u16string();
  }
 private:
  explicit QuoteSelectionTracker(content::WebContents* contents)
      : content::WebContentsObserver(contents),
        content::WebContentsUserData<QuoteSelectionTracker>(*contents) {}
  void OnTextSelectionChanged(content::RenderFrameHost* frame,
                              std::u16string_view text) override {
    if (frame == web_contents()->GetPrimaryMainFrame()) {
      QuoteSelectionDocument::GetOrCreateForCurrentDocument(frame)->text =
          text.size() <= crescent::kMaxQuoteLength ? std::u16string(text)
                                                  : std::u16string();
    }
    changes_.Notify();
  }
  base::RepeatingClosureList changes_;
  friend class content::WebContentsUserData<QuoteSelectionTracker>;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(QuoteSelectionTracker);
}  // namespace

class CrescentQuotes : public content::WebContentsObserver,
                       public TabStripModelObserver {
 public:
  explicit CrescentQuotes(BrowserWindowInterface* browser)
      : browser_(browser->GetWeakPtr()) {
    browser->GetTabStripModel()->AddObserver(this);
    prefs_.Init(browser->GetProfile()->GetPrefs());
    prefs_.Add(crescent::kSharedQuotes, base::BindRepeating(
        &CrescentQuotes::PreferenceChanged, base::Unretained(this)));
    ObserveActiveContents();
  }
  bool CanCopy() const { return Eligible(false); }
  void Copy() {
    if (!CanCopy()) return;
    Request(true);
  }
 private:
  bool Eligible(bool automatic) const {
    if (!browser_ || !web_contents() ||
        browser_->GetTabStripModel()->GetActiveWebContents() != web_contents()) return false;
    const auto& url = web_contents()->GetLastCommittedURL();
    return web_contents()->GetVisibleURL() == url &&
        web_contents()->GetFocusedFrame() == web_contents()->GetPrimaryMainFrame() &&
        crescent::CanOfferQuote(url, selection_, automatic,
            browser_->GetProfile()->IsOffTheRecord()) &&
        enterprise_data_protection::IsClipboardCopyAllowedByPolicyForUI(web_contents());
  }
  // Copy Quote in the bar over the observed page, and in no other.
  void Button(bool visible) {
    if (browser_) crescent::SetPageBarQuote(browser_.get(), web_contents(), visible);
  }
  void Reset() {
    ++generation_;
    delay_.Stop();
    remote_.reset();
    Button(false);
  }
  void PreferenceChanged() {
    Reset();
    if (browser_ && crescent::SharedQuotesEnabled(browser_->GetProfile()->GetPrefs()) && Eligible(true))
      delay_.Start(FROM_HERE, base::Milliseconds(200), base::BindOnce(
          &CrescentQuotes::Request, weak_.GetWeakPtr(), false));
  }
  void SelectionChanged() {
    selection_ = web_contents()
        ? QuoteSelectionTracker::GetOrCreateForWebContents(web_contents())->Read()
        : std::u16string();
    PreferenceChanged();
  }
  void ObserveActiveContents() {
    auto* contents = browser_ ? browser_->GetTabStripModel()->GetActiveWebContents() : nullptr;
    if (contents == web_contents()) return;
    Reset();
    selection_.clear();
    selection_changed_ = {};
    Observe(contents);
    if (contents) {
      selection_changed_ = QuoteSelectionTracker::GetOrCreateForWebContents(contents)->Subscribe(
          base::BindRepeating(&CrescentQuotes::SelectionChanged, weak_.GetWeakPtr()));
      SelectionChanged();
    }
  }
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange&,
                              const TabStripSelectionChange&) override {
    ObserveActiveContents();
  }
  void OnWebContentsFocused(content::RenderWidgetHost*) override {
    SelectionChanged();
  }
  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame()) { Reset(); selection_.clear(); }
  }
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame()) SelectionChanged();
  }
  void WebContentsDestroyed() override {
    Reset(); selection_.clear(); selection_changed_ = {}; Observe(nullptr);
  }
  void OnTabStripModelDestroyed(TabStripModel*) override {
    Reset(); selection_.clear(); selection_changed_ = {}; Observe(nullptr);
  }
  void Request(bool copy) {
    if (!Eligible(!copy)) return;
    Reset();
    auto* frame = web_contents()->GetPrimaryMainFrame();
    const auto document = frame->GetWeakDocumentPtr();
    const GURL url = web_contents()->GetLastCommittedURL();
    const auto selection = selection_;
    const uint64_t generation = generation_;
    frame->GetRemoteInterfaces()->GetInterface(remote_.BindNewPipeAndPassReceiver());
    // Binding and renderer work are bounded; navigation/selection invalidates
    // the captured document and generation before any clipboard operation.
    delay_.Start(FROM_HERE, base::Seconds(3), base::BindOnce(
        &CrescentQuotes::Reset, weak_.GetWeakPtr()));
    remote_->RequestQuoteForSelection(base::UTF16ToUTF8(selection), base::BindOnce(
        &CrescentQuotes::Generated, weak_.GetWeakPtr(), generation,
        document, url, selection, copy));
  }
  void Generated(uint64_t generation, content::WeakDocumentPtr document,
                 GURL url, std::u16string selection, bool copy,
                 const std::string& selector, shared_highlighting::LinkGenerationError error,
                 shared_highlighting::LinkGenerationReadyStatus) {
    if (generation != generation_) return;
    delay_.Stop();
    remote_.reset();
    auto* frame = document.AsRenderFrameHostIfValid();
    if (!frame || !Eligible(!copy) || frame != web_contents()->GetPrimaryMainFrame() ||
        url != web_contents()->GetLastCommittedURL() || selection != selection_ ||
        error != shared_highlighting::LinkGenerationError::kNone || selector.empty()) return;
    if (!copy) {
      Button(crescent::SharedQuotesEnabled(browser_->GetProfile()->GetPrefs()));
      return;
    }
    const GURL highlight = shared_highlighting::AppendSelectors(crescent::CleanCopyURL(url), {selector});
    if (!highlight.is_valid()) return;
    enterprise_data_protection::CopyTextToClipboard(*frame,
        crescent::QuoteClipboardText(selection, base::UTF8ToUTF16(highlight.spec())),
        base::DoNothing());
  }
  base::WeakPtr<BrowserWindowInterface> browser_;
  PrefChangeRegistrar prefs_;
  base::CallbackListSubscription selection_changed_;
  std::u16string selection_;
  uint64_t generation_ = 0;
  base::OneShotTimer delay_;
  mojo::Remote<blink::mojom::TextFragmentReceiver> remote_;
  base::WeakPtrFactory<CrescentQuotes> weak_{this};
};
DEFINE_UI_CLASS_PROPERTY_TYPE(CrescentQuotes*)
namespace crescent {
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(CrescentQuotes, kQuotes)
}
void EnsureSharedQuotes(BrowserWindowInterface* browser) {
  if (auto* view = BrowserView::GetBrowserViewForBrowser(browser))
    if (!view->GetProperty(kQuotes)) view->SetProperty(kQuotes, std::make_unique<CrescentQuotes>(browser));
}
bool CanCopyQuote(BrowserWindowInterface* browser) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  return view && view->GetProperty(kQuotes) && view->GetProperty(kQuotes)->CanCopy();
}
void CopyQuote(BrowserWindowInterface* browser) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (view && view->GetProperty(kQuotes)) view->GetProperty(kQuotes)->Copy();
}
}  // namespace crescent
