// Copyright 2026 Crescent Authors. MIT License.
// Theme variables for Crescent's own pages: see theme_vars_handler.h.
#include "crescent/theme_vars_handler.h"

#include <memory>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "chrome/browser/extensions/window_controller.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "crescent/prism_views.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "extensions/browser/extension_function_dispatcher.h"
#include "extensions/browser/extension_web_contents_observer.h"
#include "ui/native_theme/os_settings_provider.h"

namespace crescent {

namespace {

// The Space whose look `contents` shows: its tab's own (a page in a Space that is not shown keeps its look), else the active Space of `owner` (a page that is no
// tab), else none: the Profile's shown Space, which is also what a private window and a Guest window show.
std::string SpaceOfContents(content::WebContents* contents, BrowserWindowInterface* owner) {
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (profile->IsOffTheRecord() || profile->IsGuestSession()) return std::string();
  auto* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  auto* browser = tab ? tab->GetBrowserWindowInterface() : owner;
  if (!browser || !CanUseSpaces(browser)) return std::string();
  return tab ? SpaceForTab(browser, tab) : ActiveSpace(browser);
}

}  // namespace

ThemeTokens ThemeTokensForContents(content::WebContents* contents, BrowserWindowInterface* owner) {
  Profile* original = Profile::FromBrowserContext(contents->GetBrowserContext())->GetOriginalProfile();
  const std::string space = SpaceOfContents(contents, owner);
  return space.empty() ? CurrentThemeTokens(original) : SpaceThemeTokens(original, space);
}

BrowserWindowInterface* WindowOfExtensionPage(content::WebContents* contents) {
  extensions::ExtensionWebContentsObserver* observer = contents ? extensions::ExtensionWebContentsObserver::GetForWebContents(contents) : nullptr;
  extensions::WindowController* window = observer ? observer->dispatcher()->GetExtensionWindowController() : nullptr;
  return window ? window->GetBrowserWindowInterface() : nullptr;
}

std::string ThemeVarsFallbackCss() {
  return ThemeFallbackCss();
}

namespace {

class ThemeVariablesHandler : public content::WebUIMessageHandler, public content::WebContentsObserver {
 public:
  ThemeVariablesHandler(content::WebContents* contents, BrowserWindowInterface* owner);
  ThemeVariablesHandler(const ThemeVariablesHandler&) = delete;
  ThemeVariablesHandler& operator=(const ThemeVariablesHandler&) = delete;
  ~ThemeVariablesHandler() override;

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(kThemeVarsReadyMessage, base::BindRepeating(&ThemeVariablesHandler::Ready, base::Unretained(this)));
  }

  // content::WebContentsObserver: the theme, light/dark or Space look changed, or the tab came back into view (its Space may have changed): the same two
  // moments the empty page's own message is sent.
  void OnColorProviderChanged() override { Update(); }
  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility == content::Visibility::VISIBLE) Update();
  }

 private:
  void Ready(const base::ListValue&) {
    AllowJavascript();
    Send();
  }
  // A look changed (SubscribeShownLookChanged): in this page's Profile, and in its Space or in any.
  void LookChanged(const base::FilePath& profile_path, const std::string& space) {
    Profile* profile = Profile::FromBrowserContext(web_ui()->GetWebContents()->GetBrowserContext());
    if (profile->GetOriginalProfile()->GetPath() != profile_path) return;
    if (ThemeChangeAffects(space, SpaceOfContents(web_ui()->GetWebContents(), owner_.get()))) Update();
  }
  void SystemChanged(bool) { Update(); }
  // Sends the look when it is not the one the page has: a message after every one of the many changes that leave this page's look as it was would be work for nothing.
  void Update() {
    if (!IsJavascriptAllowed()) return;
    base::DictValue now = ThemeVariablesDict(ThemeTokensForContents(web_ui()->GetWebContents(), owner_.get()));
    if (!ThemeVariablesNeedSending(sent_, now)) return;
    sent_ = now.Clone();
    FireWebUIListener(kThemeVarsChangedEvent, now);
  }
  // Sends it always: a page that asks has none yet (a reload too).
  void Send() {
    base::DictValue now = ThemeVariablesDict(ThemeTokensForContents(web_ui()->GetWebContents(), owner_.get()));
    sent_ = now.Clone();
    FireWebUIListener(kThemeVarsChangedEvent, now);
  }

  base::WeakPtr<BrowserWindowInterface> owner_;
  std::optional<base::DictValue> sent_;
  base::CallbackListSubscription look_changed_;
  base::CallbackListSubscription system_changed_;
  PrefChangeRegistrar registry_;
};

ThemeVariablesHandler::ThemeVariablesHandler(content::WebContents* contents, BrowserWindowInterface* owner)
    : content::WebContentsObserver(contents),
      owner_(owner ? owner->GetWeakPtr() : base::WeakPtr<BrowserWindowInterface>()),
      look_changed_(SubscribeShownLookChanged(base::BindRepeating(&ThemeVariablesHandler::LookChanged, base::Unretained(this)))),
      // The computer's own appearance changing (an Auto look follows it) is not always a change of any window's colours.
      system_changed_(ui::OsSettingsProvider::RegisterOsSettingsChangedCallback(base::BindRepeating(&ThemeVariablesHandler::SystemChanged, base::Unretained(this)))) {
  // The registry of Spaces changing (one deleted or added, a Space's colours or look written) can change which Space a tab's page belongs to, or what that Space looks
  // like, with no window changing its Space and no preview: a page tells itself.
  if (auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext())) {
    registry_.Init(profile->GetOriginalProfile()->GetPrefs());
    registry_.Add(kWorkspaceRegistryPref, base::BindRepeating(&ThemeVariablesHandler::Update, base::Unretained(this)));
  }
}

ThemeVariablesHandler::~ThemeVariablesHandler() = default;

}  // namespace

void AddThemeVariablesHandler(content::WebUI* web_ui, BrowserWindowInterface* owner) {
  web_ui->AddMessageHandler(std::make_unique<ThemeVariablesHandler>(web_ui->GetWebContents(), owner));
}

}  // namespace crescent
