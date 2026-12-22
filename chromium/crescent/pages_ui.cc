// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_ui.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/process/kill.h"
#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/browser/webui_config.h"
#include "content/public/browser/webui_config_map.h"
#include "content/public/common/url_constants.h"
#include "crescent/appearance.h"
#include "crescent/pages_profile.h"
#include "crescent/pages_resources.h"
#include "crescent/pages_service.h"
#include "crescent/pages_urls.h"
#include "crescent/pages_view.h"
#include "crescent/prism_mark.h"
#include "crescent/theme_vars_handler.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/webui/untrusted_web_ui_controller.h"
#include "url/gurl.h"

namespace crescent {
namespace {

constexpr char kDocument[] = "page.html";

std::string_view WithoutQuery(std::string_view path) { return path.substr(0, path.find_first_of("?#")); }

const pages::Resource* FindResource(std::string_view path) {
  for (const auto& resource : pages::kResources) {
    if (resource.path == path) return &resource;
  }
  return nullptr;
}

void Send(content::WebUIDataSource::GotDataCallback callback, std::string_view name) {
  const pages::Resource* resource = FindResource(name);
  std::move(callback).Run(resource ? base::MakeRefCounted<base::RefCountedStaticMemory>(resource->data)
                                   : base::MakeRefCounted<base::RefCountedStaticMemory>(base::span<const uint8_t>()));
}

// --- chrome://crescent-page --------------------------------------------------

bool HandlesEverything(const std::string&) { return true; }

// What is served at a path takes no Profile: a page's data comes only through the page's own handler. Any path that is no file of ours is the page.
void HandlePageHostRequest(const std::string& path, content::WebUIDataSource::GotDataCallback callback) {
  const std::string_view file = WithoutQuery(path);
  if (IsThemeVarsCssPath(file)) {
    std::move(callback).Run(base::MakeRefCounted<base::RefCountedString>(ThemeVarsFallbackCss()));
    return;
  }
  if (file == "favicon.png" || file == "favicon-32.png") {
    auto png = gfx::PNGCodec::EncodeBGRASkBitmap(BuildPrismMarkBitmap(AppearanceMode::kSpectrum, file == "favicon.png" ? 32 : 64, SK_ColorTRANSPARENT), false);
    std::move(callback).Run(base::MakeRefCounted<base::RefCountedBytes>(png.value_or(std::vector<uint8_t>())));
    return;
  }
  Send(std::move(callback), FindResource(file) ? file : std::string_view(kDocument));
}

// --- The frame of an html section --------------------------------------------

// "<page>/<section>?v=<number>": the bytes of the section's file, read from what the service holds. Anything else is empty.
void HandleHtmlRequest(base::WeakPtr<PagesService> service, const std::string& path, content::WebUIDataSource::GotDataCallback callback) {
  const std::string_view file = WithoutQuery(path);
  const size_t slash = file.find('/');
  scoped_refptr<base::RefCountedString> html = service && slash != std::string_view::npos ? service->HtmlFor(file.substr(0, slash), file.substr(slash + 1)) : nullptr;
  std::move(callback).Run(html ? std::move(html) : base::MakeRefCounted<base::RefCountedString>(std::string()));
}

// The frame's source, made by its own controller: framed by a page, or opened by itself. A Private or Guest window has no service and is served nothing.
void SetUpHtmlSource(Profile* profile) {
  PagesService* service = PagesServiceFor(profile);
  auto* source = content::WebUIDataSource::CreateAndAdd(profile, kPageHtmlURL);
  source->SetRequestFilter(base::BindRepeating(&HandlesEverything), base::BindRepeating(&HandleHtmlRequest, service ? service->AsWeakPtr() : base::WeakPtr<PagesService>()));
  using Directive = network::mojom::CSPDirectiveName;
  // The sandbox, with nothing allowed, is in the response too, so the document is the same one wherever it is opened. A data source sends only the directives of its
  // own list, which has no `sandbox`: it goes in the text of this one.
  source->OverrideContentSecurityPolicy(Directive::DefaultSrc, "default-src 'none'; sandbox;");
  source->OverrideContentSecurityPolicy(Directive::ScriptSrc, "script-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::StyleSrc, "style-src 'unsafe-inline';");
  source->OverrideContentSecurityPolicy(Directive::ImgSrc, "img-src data:;");
  source->AddFrameAncestor(GURL("chrome://crescent-page"));
  source->AddFrameAncestor(GURL("chrome://crescent-start"));
}

// --- Handler -----------------------------------------------------------------

class PagesHandler : public content::WebUIMessageHandler, public content::WebContentsObserver {
 public:
  explicit PagesHandler(content::WebContents* contents) : content::WebContentsObserver(contents) {}
  PagesHandler(const PagesHandler&) = delete;
  PagesHandler& operator=(const PagesHandler&) = delete;
  ~PagesHandler() override { Leave(); }

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback("pageReady", base::BindRepeating(&PagesHandler::Ready, base::Unretained(this)));
    web_ui()->RegisterMessageCallback("pageAllow", base::BindRepeating(&PagesHandler::Allow, base::Unretained(this)));
    web_ui()->RegisterMessageCallback("pageRevoke", base::BindRepeating(&PagesHandler::Revoke, base::Unretained(this)));
    web_ui()->RegisterMessageCallback("pageHistoryAllow", base::BindRepeating(&PagesHandler::AllowHistory, base::Unretained(this)));
    web_ui()->RegisterMessageCallback("pageHistoryRevoke", base::BindRepeating(&PagesHandler::RevokeHistory, base::Unretained(this)));
  }
  void OnJavascriptDisallowed() override { Leave(); }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override { Leave(); }

  void OnVisibilityChanged(content::Visibility visibility) override {
    Watch(visibility == content::Visibility::VISIBLE);
    TellShown();
  }

 private:
  // The page to draw is the one the main frame's committed address names; the message says nothing of it.
  void Ready(const base::ListValue& args) {
    content::RenderFrameHost* frame = web_ui()->GetRenderFrameHost();
    if (args.empty() || !frame || !frame->IsInPrimaryMainFrame()) return;
    AllowJavascript();
    const std::optional<std::string> name = OwnPageName(frame->GetLastCommittedURL());
    if (!name) {
      Leave();
      ResolveJavascriptCallback(args[0], base::DictValue());  // drawn as nothing
      return;
    }
    // A Private or Guest window: no service is made or asked.
    PagesService* service = PagesServiceFor(Profile::FromWebUI(web_ui()));
    if (!service) {
      ResolveJavascriptCallback(args[0], PrivatePageView());
      return;
    }
    if (*name != name_) Leave();
    service_ = service->AsWeakPtr();
    name_ = *name;
    changes_ = service->Subscribe(base::BindRepeating(&PagesHandler::Update, base::Unretained(this)));
    Watch(web_contents()->GetVisibility() == content::Visibility::VISIBLE);
    sent_ = service->PageDict(name_);
    ResolveJavascriptCallback(args[0], sent_);
    service->WhenLoaded(base::BindOnce(&PagesHandler::TellShown, weak_.GetWeakPtr()));
  }

  // The person's OK for the hosts the page named to them. It is taken only from a page that is shown and was just clicked: a message that no click stands behind is
  // ignored. The hosts must still be the page's own.
  void Allow(const base::ListValue& args) {
    if (!viewing_ || !service_ || args.size() < 1 || !args[0].is_list()) return;
    content::WebContents* contents = web_ui()->GetWebContents();
    if (contents->GetVisibility() != content::Visibility::VISIBLE || !contents->GetPrimaryMainFrame()->ConsumeTransientUserActivation()) return;
    std::set<std::string> hosts;
    for (const base::Value& host : args[0].GetList()) {
      if (host.is_string()) hosts.insert(host.GetString());
    }
    service_->Allow(name_, hosts);
  }

  void Revoke(const base::ListValue&) {
    if (viewing_ && service_) service_->Revoke(name_);
  }

  // The person's OK to read the history of the hosts the page named to them, taken as the one above is: only from a shown page that was just clicked.
  void AllowHistory(const base::ListValue& args) {
    if (!viewing_ || !service_ || args.size() < 1 || !args[0].is_list()) return;
    content::WebContents* contents = web_ui()->GetWebContents();
    if (contents->GetVisibility() != content::Visibility::VISIBLE || !contents->GetPrimaryMainFrame()->ConsumeTransientUserActivation()) return;
    std::vector<std::string> hosts;
    for (const base::Value& host : args[0].GetList()) {
      if (host.is_string()) hosts.push_back(host.GetString());
    }
    service_->AllowHistory(name_, hosts);
  }

  void RevokeHistory(const base::ListValue&) {
    if (viewing_ && service_) service_->RevokeHistory(name_);
  }

  void Update() {
    if (!IsJavascriptAllowed() || !service_) return;
    base::DictValue now = service_->PageDict(name_);
    if (now == sent_) return;
    sent_ = std::move(now);
    FireWebUIListener("page-changed", sent_);
  }

  // Counts this place among those that show the page while its tab is the visible one of a shown window: only then may its programs run.
  void Watch(bool shown) {
    if (!service_ || name_.empty() || shown == viewing_) return;
    viewing_ = shown;
    if (shown) {
      service_->AddViewer(name_);
    } else {
      service_->HideViewer(name_);
    }
  }

  void TellShown() {
    if (viewing_ && service_) service_->Shown(name_);
  }

  // This place no longer has the page.
  void Leave() {
    changes_ = {};
    Watch(false);
    if (service_ && !name_.empty()) service_->StopIfUnshown(name_);
    name_.clear();
  }

  base::WeakPtr<PagesService> service_;
  base::CallbackListSubscription changes_;  // destroyed before what its callback reads
  std::string name_;
  bool viewing_ = false;
  base::DictValue sent_;
  base::WeakPtrFactory<PagesHandler> weak_{this};
};

// --- Controller and config ---------------------------------------------------

class CrescentPageUI : public content::WebUIController {
 public:
  explicit CrescentPageUI(content::WebUI* web_ui) : content::WebUIController(web_ui) {
    auto* source = content::WebUIDataSource::CreateAndAdd(Profile::FromWebUI(web_ui), kPageHost);
    source->SetRequestFilter(base::BindRepeating(&HandlesEverything), base::BindRepeating(&HandlePageHostRequest));
    SetUpNamedPage(web_ui, source);
    AddThemeVariablesHandler(web_ui);
  }
  WEB_UI_CONTROLLER_TYPE_DECL();
};
WEB_UI_CONTROLLER_TYPE_IMPL(CrescentPageUI)

class CrescentPageHtmlUI : public ui::UntrustedWebUIController {
 public:
  explicit CrescentPageHtmlUI(content::WebUI* web_ui) : ui::UntrustedWebUIController(web_ui) { SetUpHtmlSource(Profile::FromWebUI(web_ui)); }
  WEB_UI_CONTROLLER_TYPE_DECL();
};
WEB_UI_CONTROLLER_TYPE_IMPL(CrescentPageHtmlUI)

class CrescentPageHtmlUIConfig : public content::DefaultWebUIConfig<CrescentPageHtmlUI> {
 public:
  CrescentPageHtmlUIConfig() : DefaultWebUIConfig(content::kChromeUIUntrustedScheme, kPageHtmlHost) {}
};

class CrescentPageUIConfig : public content::DefaultWebUIConfig<CrescentPageUI> {
 public:
  CrescentPageUIConfig() : DefaultWebUIConfig(content::kChromeUIScheme, kPageHost) {}
};

}  // namespace

void RegisterPagesWebUIConfig(content::WebUIConfigMap& map) {
  map.AddWebUIConfig(std::make_unique<CrescentPageUIConfig>());
  map.AddUntrustedWebUIConfig(std::make_unique<CrescentPageHtmlUIConfig>());
}

bool IsNamedPageRequest(const std::string& path) {
  const std::string_view file = WithoutQuery(path);
  if (file == "page.js" || file == "page.css") return true;
  return (file.empty() || file == "/") && (path.starts_with("?page=") || path.starts_with("/?page="));
}

void ServeNamedPageFile(const std::string& path, content::WebUIDataSource::GotDataCallback callback) {
  const std::string_view file = WithoutQuery(path);
  const pages::Resource* document = FindResource(kDocument);
  if (FindResource(file) || !document) {
    Send(std::move(callback), file);
    return;
  }
  // In the empty page's place typing still opens the command bar: the document gets the empty page's own script too, served by that host.
  std::string html(document->data.begin(), document->data.end());
  if (const size_t end = html.find("</body>"); end != std::string::npos) html.insert(end, "<script src=\"/start.js\"></script>\n");
  std::move(callback).Run(base::MakeRefCounted<base::RefCountedString>(std::move(html)));
}

void SetUpNamedPage(content::WebUI* web_ui, content::WebUIDataSource* source) {
  using Directive = network::mojom::CSPDirectiveName;
  source->OverrideContentSecurityPolicy(Directive::DefaultSrc, "default-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::ScriptSrc, "script-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::StyleSrc, "style-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::ImgSrc, "img-src 'self';");
  source->OverrideContentSecurityPolicy(Directive::FontSrc, "font-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::ConnectSrc, "connect-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FrameSrc, "frame-src chrome-untrusted://crescent-page-html/;");
  source->OverrideContentSecurityPolicy(Directive::FormAction, "form-action 'none';");
  source->OverrideContentSecurityPolicy(Directive::BaseURI, "base-uri 'none';");
  web_ui->AddRequestableScheme(content::kChromeUIUntrustedScheme);
  web_ui->AddMessageHandler(std::make_unique<PagesHandler>(web_ui->GetWebContents()));
}

}  // namespace crescent
