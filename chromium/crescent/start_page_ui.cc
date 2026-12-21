// Copyright 2026 Crescent Authors. MIT License.
// chrome://crescent-start, the empty page a new tab and an empty Space show:
// the Space's colours and nothing else (crescent/start_page_policy.h). Page
// files live in chromium/crescent/start_page/ and are embedded at build time.
#include "crescent/start_page.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/url_constants.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/omnibox/browser/omnibox_text_util.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/browser/webui_config.h"
#include "content/public/browser/webui_config_map.h"
#include "content/public/common/url_constants.h"
#include "crescent/appearance.h"
#include "crescent/command_bar.h"
#include "crescent/prism_mark.h"
#include "crescent/prism_views.h"
#include "crescent/start_page_policy.h"
#include "crescent/start_page_resources.h"
#include "crescent/theme_vars_handler.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/gfx/codec/png_codec.h"

namespace crescent {
namespace {

// --- Resources ---------------------------------------------------------------

std::string_view RequestPath(std::string_view path) {
  path = path.substr(0, path.find_first_of("?#"));
  return path.empty() ? std::string_view("start.html") : path;
}

const start_page::Resource* FindResource(std::string_view path) {
  for (const auto& resource : start_page::kResources)
    if (resource.path == RequestPath(path)) return &resource;
  return nullptr;
}

// The Prism mark as a picture: the tab's favicons (the page itself shows no mark).
int MarkSize(std::string_view path) {
  path = RequestPath(path);
  if (path == "favicon.png") return 32;
  if (path == "favicon-32.png") return 64;
  return 0;
}

bool ShouldHandle(const std::string& path) {
  return FindResource(path) || MarkSize(path) || IsThemeVarsCssPath(path);
}

// What this data source serves at a path is the same for every Profile: it takes none (a request does not say who asks, and another trusted page can load any file
// or picture here), so nothing of a person's choices, such as the Spectrum or Mono mark, is in one.
void HandleRequest(const std::string& path, content::WebUIDataSource::GotDataCallback callback) {
  // theme.css: the --crescent-* variables with fixed values, the same for every Profile and Space. A request for a file does not say who asks (chrome://version
  // may link this host's stylesheet), so nothing of a person's look is served here; it comes through the page's own handler (crescent/theme_vars_handler.h).
  if (IsThemeVarsCssPath(path)) {
    std::move(callback).Run(base::MakeRefCounted<base::RefCountedString>(ThemeVarsFallbackCss()));
    return;
  }
  if (const int size = MarkSize(path)) {
    // The Spectrum mark, whatever the Profile chose: an adaptive mark belongs to the browser's own chrome.
    auto png = gfx::PNGCodec::EncodeBGRASkBitmap(
        BuildPrismMarkBitmap(AppearanceMode::kSpectrum, size, SK_ColorTRANSPARENT), false);
    std::move(callback).Run(base::MakeRefCounted<base::RefCountedBytes>(
        png.value_or(std::vector<uint8_t>())));
    return;
  }
  std::move(callback).Run(
      base::MakeRefCounted<base::RefCountedStaticMemory>(FindResource(path)->data));
}

// --- What the page shows -----------------------------------------------------

base::DictValue LookDict(const StartPageLook& look) {
  base::DictValue colors;
  colors.Set("top", StartPageCss(look.top));
  colors.Set("bottom", StartPageCss(look.bottom));
  return base::DictValue().Set("colors", std::move(colors)).Set("dark", look.dark);
}

// Only the tab's Space colours: the page has nothing else to say. Which look is the tab's: ThemeTokensForContents (crescent/theme_vars_handler.h).
base::DictValue PageInfo(content::WebContents* contents) {
  const ThemeTokens tokens = ThemeTokensForContents(contents);
  return base::DictValue().Set("look", LookDict(StartPageLookFor(tokens, tokens.accent)));
}

// --- Handler -----------------------------------------------------------------

class StartPageHandler : public content::WebUIMessageHandler,
                         public content::WebContentsObserver {
 public:
  explicit StartPageHandler(content::WebContents* contents)
      : content::WebContentsObserver(contents) {}
  StartPageHandler(const StartPageHandler&) = delete;
  StartPageHandler& operator=(const StartPageHandler&) = delete;
  ~StartPageHandler() override = default;

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        "startPageReady",
        base::BindRepeating(&StartPageHandler::Ready, base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "openBar", base::BindRepeating(&StartPageHandler::OpenBar, base::Unretained(this)));
  }

  // content::WebContentsObserver: the theme, light/dark or Space look
  // changed, or the tab came back into view (its Space may have changed).
  void OnColorProviderChanged() override { Update(); }
  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility == content::Visibility::VISIBLE) Update();
  }

 private:
  void Ready(const base::ListValue& args) {
    if (args.empty()) return;
    AllowJavascript();
    ResolveJavascriptCallback(args[0], PageInfo(web_ui()->GetWebContents()));
  }
  void OpenBar(const base::ListValue& args) {
    // A typed character, or pasted text: cleaned as the address bar cleans
    // a paste (a URL wrapped across lines, a "javascript:" prefix), then one
    // line of at most 2,048 units.
    const std::string* text = args.empty() ? nullptr : args[0].GetIfString();
    const bool pasted = args.size() > 1 && args[1].is_bool() && args[1].GetBool();
    std::u16string value = text ? base::UTF8ToUTF16(*text) : std::u16string();
    if (pasted) value = omnibox::SanitizeTextForPaste(value);
    OpenCommandBarForStartPage(web_ui()->GetWebContents(), StartPageBarText(value), pasted);
  }
  void Update() {
    if (IsJavascriptAllowed())
      FireWebUIListener("start-page-changed", PageInfo(web_ui()->GetWebContents()));
  }
};

// --- Controller and config ---------------------------------------------------

class StartPageUI : public content::WebUIController {
 public:
  explicit StartPageUI(content::WebUI* web_ui) : content::WebUIController(web_ui) {
    auto* profile = Profile::FromWebUI(web_ui);
    auto* source = content::WebUIDataSource::CreateAndAdd(profile, kStartPageHost);
    source->SetRequestFilter(base::BindRepeating(&ShouldHandle),
                             base::BindRepeating(&HandleRequest));
    // Everything is local; nothing is fetched from the network, and the page itself draws no pictures.
    source->OverrideContentSecurityPolicy(network::mojom::CSPDirectiveName::ImgSrc, "img-src 'self';");
    source->OverrideContentSecurityPolicy(network::mojom::CSPDirectiveName::FontSrc, "font-src 'none';");
    source->OverrideContentSecurityPolicy(network::mojom::CSPDirectiveName::ConnectSrc,
                                          "connect-src 'none';");
    web_ui->AddMessageHandler(std::make_unique<StartPageHandler>(web_ui->GetWebContents()));
    AddThemeVariablesHandler(web_ui);
  }
  WEB_UI_CONTROLLER_TYPE_DECL();
};
WEB_UI_CONTROLLER_TYPE_IMPL(StartPageUI)

class StartPageUIConfig : public content::DefaultWebUIConfig<StartPageUI> {
 public:
  StartPageUIConfig() : DefaultWebUIConfig(content::kChromeUIScheme, kStartPageHost) {}
};

}  // namespace

void RegisterStartPageWebUIConfig(content::WebUIConfigMap& map) {
  map.AddWebUIConfig(std::make_unique<StartPageUIConfig>());
}

}  // namespace crescent
