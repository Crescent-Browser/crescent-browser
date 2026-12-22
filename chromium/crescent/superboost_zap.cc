// Copyright 2026 Crescent Authors. MIT License.
// Zap in the browser: see superboost_zap.h.
#include "crescent/superboost_zap.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/string_escape.h"
#include "base/memory/weak_ptr.h"
#include "base/path_service.h"
#include "base/process/kill.h"
#include "base/scoped_observation.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/extensions/tab_helper.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_paths.h"
#include "components/input/native_web_keyboard_event.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/render_widget_host_observer.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/config_service.h"
#include "crescent/notices.h"
#include "crescent/superboost_plan.h"
#include "crescent/superboost_read.h"
#include "crescent/superboost_service.h"
#include "crescent/superboost_zap_policy.h"
#include "extensions/browser/extension_api_frame_id_map.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"
#include "extensions/browser/script_executor.h"
#include "extensions/common/extension.h"
#include "extensions/common/mojom/code_injection.mojom.h"
#include "extensions/common/mojom/execution_world.mojom-shared.h"
#include "extensions/common/mojom/host_id.mojom.h"
#include "extensions/common/mojom/match_origin_as_fallback.mojom-shared.h"
#include "extensions/common/mojom/run_location.mojom-shared.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/tokens/tokens.h"
#include "third_party/blink/public/mojom/script/script_evaluation_params.mojom-shared.h"
#include "ui/base/base_window.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/events/types/event_type.h"
#include "ui/views/event_monitor.h"
#include "url/gurl.h"

namespace crescent {
namespace {

constexpr char kStopScript[] = "(() => { const zap = Object.getOwnPropertyDescriptor(globalThis, '__crescentZap'); if (zap) zap.value.stop(); })()";
// How often in a row a request for the next pick may be dropped by the renderer (the extension's scripts changing does that) before picking ends.
constexpr int kMaxDropped = 5;

#if BUILDFLAG(IS_MAC)
constexpr std::u16string_view kUndoKey = u"\u2318Z";
#else
constexpr std::u16string_view kUndoKey = u"Ctrl+Z";
#endif

content::WebContents* ActivePage(BrowserWindowInterface* browser) {
  auto* tab = browser ? browser->GetTabStripModel()->GetActiveTab() : nullptr;
  return tab ? tab->GetContents() : nullptr;
}

std::string Today() {
  base::Time::Exploded now;
  base::Time::Now().LocalExplode(&now);
  return base::StringPrintf("%04d-%02d-%02d", now.year, now.month, now.day_of_month);
}

// The picker's text, from the SuperBoost extension's folder in the browser's resources; empty when it cannot be read.
std::string ReadPicker() {
  base::FilePath resources;
  std::string script;
  if (!base::PathService::Get(chrome::DIR_RESOURCES, &resources) ||
      !base::ReadFileToStringWithMaxSize(resources.AppendASCII(kSuperBoostResourcesFolder).AppendASCII("zap.js"), &script, 1024 * 1024)) {
    return std::string();
  }
  return script;
}

void Removed(base::WeakPtr<BrowserWindowInterface> browser, BoostZapResult result) {
  if (!browser) return;
  if (!result.write.ok()) ShowTextNotice(browser.get(), u"Zap not removed: " + base::UTF8ToUTF16(result.write.message));
}

// Picking on one page. It stays with the page once made, and does nothing while it is not on. It ends when the page is left, when its tab is not the window's active
// one any more, when the extension goes, and on Escape anywhere in the window. Every answer that arrives after it has ended is dropped.
class ZapSession : public content::WebContentsObserver,
                   public content::WebContentsUserData<ZapSession>,
                   public content::RenderWidgetHostObserver,
                   public extensions::ExtensionRegistryObserver,
                   public ui::EventObserver {
 public:
  ~ZapSession() override { Disconnect(); }

  bool active() const { return active_; }

  void Start(BrowserWindowInterface* browser, SuperBoostZapTarget target) {
    End();
    content::RenderFrameHost* frame = web_contents()->GetPrimaryMainFrame();
    tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
    if (!frame || !SuperBoostMayAct(web_contents(), frame) || !tab || !tab->IsActivated()) return;
    active_ = true;
    browser_ = browser->GetWeakPtr();
    target_ = std::move(target);
    document_ = frame->GetDocumentToken();
    turns_.Reset();
    dropped_ = 0;
    // Another tab or the other page of a split view taking the window, and the tab moving to another one, end it.
    deactivated_ = tab->RegisterWillDeactivate(base::BindRepeating(&ZapSession::OnTabLeft, base::Unretained(this)));
    detaching_ = tab->RegisterWillDetach(base::BindRepeating(&ZapSession::OnTabDetaching, base::Unretained(this)));
    extensions_.Observe(extensions::ExtensionRegistry::Get(web_contents()->GetBrowserContext()));
    // Escape from the sidebar, the address field or anything else of this window. The page's own Escape is taken below, before the page.
    window_keys_ = views::EventMonitor::CreateWindowMonitor(this, browser->GetWindow()->GetNativeWindow(), {ui::EventType::kKeyPressed});
    // The keys go to the page from now on, also when "Zap…" was a button of a popover.
    web_contents()->Focus();
    content::RenderWidgetHost* widget = frame->GetRenderWidgetHost();
    key_callback_ = base::BindRepeating(&ZapSession::OnKey, base::Unretained(this));
    widget->AddKeyPressEventCallback(key_callback_);
    widget_.Observe(widget);
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING}, base::BindOnce(&ReadPicker),
                                                 base::BindOnce(&ZapSession::ScriptRead, weak_.GetWeakPtr()));
  }

  void End() {
    if (!active_) return;
    active_ = false;
    weak_.InvalidateWeakPtrs();
    Disconnect();
    content::RenderFrameHost* frame = LiveFrame();
    if (frame) Run(frame, kStopScript, /*await=*/false, base::DoNothing());
    script_.clear();
  }

  // extensions::ExtensionRegistryObserver: without the extension there is no world to pick in.
  void OnExtensionUnloaded(content::BrowserContext*, const extensions::Extension* extension, extensions::UnloadedExtensionReason) override {
    if (extension->id() == kSuperBoostExtensionId) End();
  }
  void OnShutdown(extensions::ExtensionRegistry*) override { extensions_.Reset(); }

  // ui::EventObserver:
  void OnEvent(const ui::Event& event) override {
    if (!event.IsKeyEvent() || event.AsKeyEvent()->key_code() != ui::VKEY_ESCAPE) return;
    if (event.flags() & (ui::EF_SHIFT_DOWN | ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN | ui::EF_COMMAND_DOWN)) return;
    // Posted: this monitor cannot go from inside its own call, and a page's Escape is still to be taken by OnKey.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ZapSession::End, weak_.GetWeakPtr()));
  }

  // content::WebContentsObserver: leaving the page ends it, also a page's own change of its address.
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted()) End();
  }
  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility == content::Visibility::HIDDEN) End();
  }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override { End(); }

  // content::RenderWidgetHostObserver:
  void RenderWidgetHostDestroyed(content::RenderWidgetHost*) override {
    // The page is going: there is no picker left to stop, and the page is not to be asked about now.
    widget_.Reset();
    Disconnect();
    active_ = false;
    weak_.InvalidateWeakPtrs();
  }

 private:
  friend class content::WebContentsUserData<ZapSession>;

  explicit ZapSession(content::WebContents* contents) : content::WebContentsObserver(contents), content::WebContentsUserData<ZapSession>(*contents) {}

  void Disconnect() {
    if (content::RenderWidgetHost* widget = widget_.GetSource()) {
      widget->RemoveKeyPressEventCallback(key_callback_);
      widget_.Reset();
    }
    window_keys_.reset();
    deactivated_ = {};
    detaching_ = {};
    extensions_.Reset();
  }

  void OnTabLeft(tabs::TabInterface*) { End(); }
  void OnTabDetaching(tabs::TabInterface*, tabs::TabInterface::DetachReason) { End(); }

  content::RenderFrameHost* LiveFrame() {
    content::RenderFrameHost* frame = web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
    return frame && SuperBoostMayAct(web_contents(), frame) && frame->GetDocumentToken() == document_ ? frame : nullptr;
  }

  // Escape ends picking and Undo takes the last Zap back. Both are the browser's, before the page: no page can keep them from working.
  bool OnKey(const input::NativeWebKeyboardEvent& event) {
    if (!active_ || (event.GetType() != blink::WebInputEvent::Type::kRawKeyDown && event.GetType() != blink::WebInputEvent::Type::kKeyDown)) return false;
    const int modifiers = event.GetModifiers() & (blink::WebInputEvent::kShiftKey | blink::WebInputEvent::kControlKey | blink::WebInputEvent::kAltKey |
                                                  blink::WebInputEvent::kMetaKey);
    if (event.windows_key_code == ui::VKEY_ESCAPE && modifiers == 0) {
      // Not from inside the widget's own walk of its callbacks.
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ZapSession::End, weak_.GetWeakPtr()));
      return true;
    }
#if BUILDFLAG(IS_MAC)
    constexpr int kCommand = blink::WebInputEvent::kMetaKey;
#else
    constexpr int kCommand = blink::WebInputEvent::kControlKey;
#endif
    if (event.windows_key_code == ui::VKEY_Z && modifiers == kCommand) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ZapSession::Undo, weak_.GetWeakPtr()));
      return true;
    }
    return false;
  }

  void Notice(const std::u16string& text) {
    if (browser_) ShowTextNotice(browser_.get(), text);
  }

  void Run(content::RenderFrameHost* frame, const std::string& code, bool await, extensions::ScriptExecutor::ScriptFinishedCallback done) {
    extensions::TabHelper* helper = extensions::TabHelper::FromWebContents(web_contents());
    if (!helper) return;
    std::vector<extensions::mojom::JSSourcePtr> sources;
    sources.push_back(extensions::mojom::JSSource::New(code, GURL()));
    helper->script_executor()->ExecuteScript(
        extensions::mojom::HostID(extensions::mojom::HostID::HostType::kExtensions, kSuperBoostExtensionId),
        extensions::mojom::CodeInjection::NewJs(extensions::mojom::JSInjection::New(
            std::move(sources), extensions::mojom::ExecutionWorld::kIsolated, /*world_id=*/std::nullopt,
            await ? blink::mojom::WantResultOption::kWantResult : blink::mojom::WantResultOption::kNoResult, blink::mojom::UserActivationOption::kDoNotActivate,
            await ? blink::mojom::PromiseResultOption::kAwait : blink::mojom::PromiseResultOption::kDoNotWait)),
        extensions::ScriptExecutor::SPECIFIED_FRAMES, {extensions::ExtensionApiFrameIdMap::GetFrameId(frame)}, extensions::mojom::MatchOriginAsFallbackBehavior::kNever,
        extensions::mojom::RunLocation::kDocumentEnd, extensions::ScriptExecutor::DEFAULT_PROCESS, GURL(), std::move(done));
  }

  void ScriptRead(std::string script) {
    if (script.empty()) {
      Notice(u"Zap is missing from this copy of Crescent.");
      End();
      return;
    }
    // The file is a function; it is called with the line the page shows. The boost's other sites are not given to the page.
    script_ = std::move(script) + "(" + base::GetQuotedJSONString(target_.line) + ")";
    Notice(base::UTF8ToUTF16(target_.line + target_.more) + u". Press an element to hide it. Esc ends, " + std::u16string(kUndoKey) + u" undoes.");
    Await();
  }

  // Asks the page for the next thing the person does.
  void Await() {
    content::RenderFrameHost* frame = LiveFrame();
    if (!frame) {
      End();
      return;
    }
    Run(frame, script_, /*await=*/true,
        base::BindOnce(&ZapSession::Answered, weak_.GetWeakPtr(), extensions::ExtensionApiFrameIdMap::GetDocumentId(frame)));
  }

  void Answered(extensions::ExtensionApiFrameIdMap::DocumentId document_id, std::vector<extensions::ScriptExecutor::FrameResult> results) {
    if (!LiveFrame() || results.size() != 1 || !results[0].frame_responded || !results[0].error.empty() || results[0].document_id != document_id) {
      End();
      return;
    }
    const base::DictValue* answer = results[0].value.GetIfDict();
    // A request that was dropped before it ran is answered as one that ran, with no value and no address.
    if (!answer && !results[0].url.is_valid() && ++dropped_ <= kMaxDropped) {
      Await();
      return;
    }
    const std::string* kind = answer ? answer->FindString("kind") : nullptr;
    if (!kind) {
      End();
      return;
    }
    dropped_ = 0;
    if (*kind == "picked") {
      const std::string* text = answer->FindString("selector");
      // Untrusted text: taken only as the core would write it, which is then what the picker tested against the page.
      const std::optional<std::string> selector = text ? config::ReportedZapSelector(*text) : std::nullopt;
      if (selector) {
        if (turns_.Add()) {
          Write(*selector, /*remove=*/false);
        } else {
          Await();  // a press while an undo is being written is dropped
        }
        return;
      }
    } else if (*kind == "spoiled") {
      Notice(u"The page changed the outline, so picking ended. Nothing was hidden.");
      End();
      return;
    } else if (*kind != "unchoosable") {
      End();
      return;
    }
    Notice(u"Crescent can't name that element, so it can't be zapped.");
    Await();
  }

  void Undo() {
    if (!active_) return;
    if (const std::optional<std::string> selector = turns_.Undo()) {
      Write(*selector, /*remove=*/true);
    } else if (!turns_.writing()) {
      Notice(u"Nothing to undo.");
    }
  }

  void Write(const std::string& selector, bool remove) {
    ConfigService* config = ConfigService::Get();
    if (!config) {
      End();
      return;
    }
    BoostZapChange change;
    change.id = target_.id;
    change.selector = selector;
    change.remove = remove;
    change.date = Today();
    change.create = target_.create;
    change.http_toml = target_.create && target_.http_toml;
    change.toml_seen = target_.toml_seen;
    change.zap_seen = target_.zap_seen;
    config->WriteBoostZap(std::move(change), base::BindOnce(&ZapSession::Written, weak_.GetWeakPtr(), selector, remove));
  }

  void Written(const std::string& selector, bool remove, BoostZapResult result) {
    turns_.Written(selector, remove, result.write.status == config::WriteStatus::kOk);
    if (!result.write.ok()) {
      Notice((remove ? u"Zap not undone: " : u"Not zapped: ") + base::UTF8ToUTF16(result.write.message));
      End();
      return;
    }
    target_.create = false;
    target_.toml_seen = result.toml_seen;
    target_.zap_seen = result.zap_seen;
    if (remove) {
      Notice(u"Undone.");
      return;  // the page is still being asked for the next pick
    }
    if (result.write.status == config::WriteStatus::kOk) {
      Notice(u"Zapped. " + std::u16string(kUndoKey) + u" undoes it, Esc ends.");
    } else {
      Notice(base::UTF8ToUTF16(result.write.message));
    }
    Await();
  }

  bool active_ = false;
  int dropped_ = 0;
  base::WeakPtr<BrowserWindowInterface> browser_;
  SuperBoostZapTarget target_;
  blink::DocumentToken document_;
  std::string script_;
  SuperBoostZapTurns turns_;
  std::unique_ptr<views::EventMonitor> window_keys_;
  base::CallbackListSubscription deactivated_;
  base::CallbackListSubscription detaching_;
  base::ScopedObservation<extensions::ExtensionRegistry, extensions::ExtensionRegistryObserver> extensions_{this};
  content::RenderWidgetHost::KeyPressEventCallback key_callback_;
  base::ScopedObservation<content::RenderWidgetHost, content::RenderWidgetHostObserver> widget_{this};
  base::WeakPtrFactory<ZapSession> weak_{this};
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(ZapSession);

// The service and the active page, when Zap may be asked for on it.
SuperBoostService* ZapServiceFor(BrowserWindowInterface* browser, content::WebContents* page) {
  if (!browser || !page) return nullptr;
  SuperBoostService* service = SuperBoostService::Get(browser->GetProfile());
  content::RenderFrameHost* main = page->GetPrimaryMainFrame();
  if (!service || !SuperBoostMayAct(page, main)) return nullptr;
  const GURL& url = main->GetLastCommittedURL();
  return config::BoostPageRefused(url.host(), url.path()) ? nullptr : service;
}

}  // namespace

bool CanZapSuperBoost(BrowserWindowInterface* browser) { return ZapServiceFor(browser, ActivePage(browser)) != nullptr; }

bool IsSuperBoostZapping(BrowserWindowInterface* browser) {
  content::WebContents* page = ActivePage(browser);
  ZapSession* session = page ? ZapSession::FromWebContents(page) : nullptr;
  return session && session->active();
}

void ToggleSuperBoostZap(BrowserWindowInterface* browser) {
  content::WebContents* page = ActivePage(browser);
  if (ZapSession* session = page ? ZapSession::FromWebContents(page) : nullptr; session && session->active()) {
    session->End();
    return;
  }
  SuperBoostService* service = ZapServiceFor(browser, page);
  if (!service) return;
  // Without the extension there is no world to pick in; without a read there is no telling what a boost of this site holds.
  if (!service->extension_attached() || !service->engine()->has_read()) {
    ShowTextNotice(browser, u"SuperBoost is still starting. Try again in a moment.");
    return;
  }
  const GURL& url = page->GetPrimaryMainFrame()->GetLastCommittedURL();
  const ConfigService* config = ConfigService::Get();
  SuperBoostZapTarget target = SuperBoostZapTargetFor(*service->engine()->snapshot(), url.scheme(), url.host(), url.path(), url.PathForRequest(),
                                                      config && config->may_change_files(), SuperBoostOs(), &SuperBoostIsPublicSuffix);
  if (!target.block.empty()) {
    ShowTextNotice(browser, u"Zap can't start: " + base::UTF8ToUTF16(target.block));
    return;
  }
  ZapSession::CreateForWebContents(page);
  ZapSession::FromWebContents(page)->Start(browser, std::move(target));
}

void RemoveSuperBoostZap(BrowserWindowInterface* browser, const std::string& id, size_t index, const std::string& selector, const std::string& toml_seen,
                         const std::string& zap_seen) {
  ConfigService* config = ConfigService::Get();
  if (!config || !browser) return;
  // Picking holds what it saw of the files, so it ends before they are changed from elsewhere.
  content::WebContents* page = ActivePage(browser);
  if (ZapSession* session = page ? ZapSession::FromWebContents(page) : nullptr) session->End();
  BoostZapChange change;
  change.id = id;
  change.selector = selector;
  change.remove = true;
  change.index = index;
  change.toml_seen = toml_seen;
  change.zap_seen = zap_seen;
  config->WriteBoostZap(std::move(change), base::BindOnce(&Removed, browser->GetWeakPtr()));
}

}  // namespace crescent
