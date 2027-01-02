// Copyright 2026 Crescent Authors. MIT License.
// chrome://crescent-welcome: the seven-step Prism onboarding. Page resources
// live in chromium/crescent/onboarding/ and are embedded at build time.
#include "crescent/import_in_place_gate.h"
#include "crescent/onboarding.h"
#include "crescent/file_settings.h"
#include "crescent/recovery_kit_file.h"
#include "crescent/default_browser.h"
#include "crescent/default_browser_trial.h"
#include "crescent/default_browser_trial_prefs.h"
#include "crescent/start_page.h"
#include "crescent/import_sources.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/feature_list.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/content_settings/host_content_settings_map_factory.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/chrome_features.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/webui_url_constants.h"
#include "components/content_settings/core/browser/cookie_settings.h"
#include "components/content_settings/core/browser/host_content_settings_map.h"
#include "components/content_settings/core/common/content_settings.h"
#include "components/content_settings/core/common/content_settings_types.h"
#include "components/content_settings/core/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/service_process_host.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/browser/webui_config.h"
#include "content/public/browser/webui_config_map.h"
#include "content/public/common/url_constants.h"
#include "crescent/appearance.h"
#include "crescent/space_theme_editor.h"
#include "crescent/prism_views.h"
#include "ui/native_theme/native_theme.h"
#include "base/supports_user_data.h"
#include "chrome/browser/ui/profiles/profile_picker.h"
#include "components/signin/public/base/signin_buildflags.h"
#include "crescent/cloud_account.h"
#include "crescent/cloud_account_policy.h"
#include "crescent/content_blocking_mirror.h"
#include "crescent/content_blocking_prefs.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/sync_client_available.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/cloud_social_auth.h"
#include "crescent/mac_sync.h"
#include "crescent/quick_window.h"
#endif
#include "crescent/hub_routes.h"
#include "crescent/themes.h"
#include "crescent/browser_import.h"
#include "crescent/browser_import_files.h"
#include "crescent/source_safe_storage.h"
#include "crescent/import_keychain.h"
#include "crescent/import_review.h"
#include "crescent/browser_import_parser.mojom.h"
#include "crescent/mac_notifications.h"
#include "crescent/onboarding_resources.h"
#include "crescent/prism_mark.h"
#include "crescent/settings_icons.h"
#include "crescent/settings_shortcut_catalog.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/settings_features.h"
#include "crescent/settings_policy.h"
#include "crescent/folder_registry.h"
#include "crescent/onboarding_spaces.h"
#include "crescent/welcome_window_policy.h"
#include "crescent/phone_sync.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/sidebar_commands.h"
#include "crescent/snapshot_ui.h"
#include "crescent/window_pins.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "net/base/ip_address.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/gfx/codec/png_codec.h"
#include "url/url_constants.h"

namespace crescent {
namespace {

// --- Resources ---------------------------------------------------------------

std::string_view RequestPath(std::string_view path) {
  path = path.substr(0, path.find_first_of("?#"));
  if (path == "guide") return "guide.html";  // Getting Started (kGuideURL)
  if (path == "practice") return "practice.html";
  return path.empty() ? std::string_view("welcome.html") : path;
}

// The welcome page and Getting Started share this WebUI; each is found apart,
// by the file the address serves.
std::string_view ServedFile(const GURL& url) {
  if (!url.SchemeIs(content::kChromeUIScheme) || url.host() != kOnboardingHost) return {};
  const std::string_view path = url.path();
  return RequestPath(path.empty() ? path : path.substr(1));
}
bool IsGuideURL(const GURL& url) {
  return ServedFile(url) == "guide.html";
}
[[maybe_unused]] bool IsWelcomeURL(const GURL& url) {
  return ServedFile(url) == "welcome.html";
}

const onboarding::Resource* FindResource(std::string_view path) {
  for (const auto& resource : onboarding::kResources)
    if (resource.path == RequestPath(path)) return &resource;
  return nullptr;
}

bool IsFavicon(std::string_view path) {
  return RequestPath(path) == "favicon.png" || RequestPath(path) == "favicon-32.png";
}

bool ShouldHandle(const std::string& path) {
  return FindResource(path) || IsFavicon(path);
}

void HandleRequest(base::WeakPtr<Profile> profile, const std::string& path,
                   content::WebUIDataSource::GotDataCallback callback) {
  if (IsFavicon(path)) {
    // Favicon for Crescent pages: the Prism mark in this Profile's mode.
    const auto mode = ReadAppearanceMode(profile ? profile->GetPrefs() : nullptr);
    const int size = RequestPath(path) == "favicon.png" ? 16 : 32;
    auto png = gfx::PNGCodec::EncodeBGRASkBitmap(
        BuildPrismMarkBitmap(mode, size * 2, SK_ColorTRANSPARENT), false);
    std::move(callback).Run(base::MakeRefCounted<base::RefCountedBytes>(
        png.value_or(std::vector<uint8_t>())));
    return;
  }
  const auto* resource = FindResource(path);
  std::move(callback).Run(base::MakeRefCounted<base::RefCountedStaticMemory>(resource->data));
}

// --- Import sources ----------------------------------------------------------

// The sources come from the importer's table (import_sources.h).
const ImportSourceInfo* SourceById(std::string_view id) {
  return FindImportSourceById(id);
}

// Automated QA passes a synthetic folder here, so detection never looks at a
// person's real browser data: "Application Support" itself on macOS, and on
// Windows a folder holding "Local" and "Roaming". (On macOS base::GetHomeDir()
// is NSHomeDirectory() and ignores HOME.)
constexpr char kImportSourceRootSwitch[] = "crescent-import-source-root";

ImportFolders SourceRoots() {
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->HasSwitch(kImportSourceRootSwitch)) return SystemImportFolders();
  ImportFolders out;
  const auto root = command_line->GetSwitchValuePath(kImportSourceRootSwitch);
  if (!root.IsAbsolute() || root.ReferencesParent()) return out;
  out.support = root;
  out.local = root.AppendASCII("Local");
  out.roaming = root.AppendASCII("Roaming");
  return out;
}

// The sources to list, and where each one found is (by id).
using DetectedSources = std::pair<base::ListValue, std::map<std::string, base::FilePath>>;

// Existence checks only: no source file is opened or read here.
DetectedSources DetectSources() {
  const auto roots = SourceRoots();
  DetectedSources detected;
  for (const auto& source : kImportSources) {
    if (source.file) continue;  // A file the person picks, never found.
    const auto folder = UsualSourceFolder(source, roots);
    const bool found = !folder.empty() && base::DirectoryExists(folder) &&
                       base::PathExists(folder.AppendASCII(source.marker));
    // The main sources always, any other only when it is on this Mac.
    if (!found && !source.primary) continue;
    if (found) detected.second.emplace(source.id, folder);
    // Saved passwords can't be read on a PC, so none are offered there.
    const bool passwords = ImportOffersPasswords(source);
    base::ListValue tags;
    ForEachImportTag(source, [&](std::string_view tag) { tags.Append(std::string(tag)); });
    detected.first.Append(base::DictValue()
                    .Set("id", std::string(source.id))
                    .Set("name", std::string(source.name))
                    .Set("found", found)
                    .Set("color", std::string(source.color))
                    .Set("letter", std::string(source.name.substr(0, 1)))
                    .Set("tags", std::move(tags))
                    .Set("brings", std::string(source.brings))
                    .Set("leftOut", std::string(source.left_out))
                    // Reading it will show macOS's Keychain prompt: what to say first.
                    .Set("keychainNote", found && SourceNeedsKey(folder, std::string(source.name))
                                             ? KeychainNote(source)
                                             : std::string())
                    // Its saved passwords can come too (the import sheet's "Also import saved passwords"), and the
                    // Keychain item macOS will ask about for them. Empty: none Crescent can read (Firefox, Zen).
                    .Set("passwordsItem", passwords ? KeychainItem(source) : std::string()));
  }
  return detected;
}

// Reads a source from its usual folder; off the UI thread, where finding that
// folder may look for it.
ImportSnapshotBytes ReadUsualSource(const std::string& id, scoped_refptr<SourceSafeStorage> key) {
  const auto* source = SourceById(id);  // Checked before it was queued.
  return ReadBrowserImportSnapshot(UsualSourceFolder(*source, SourceRoots()), std::string(source->name),
                                   std::move(key));
}

// --- Handler -----------------------------------------------------------------

constexpr char kJobs[] = "crescent.import_jobs";

struct FavoriteChoice {
  std::string_view id;
  std::string_view url;
  std::string_view title;
};
constexpr FavoriteChoice kFavoriteChoices[] = {
    {"calendar", "https://calendar.google.com/", "Calendar"},
    {"gmail", "https://mail.google.com/", "Gmail"},
    {"slack", "https://app.slack.com/", "Slack"},
    {"notion", "https://notion.so/", "Notion"},
    {"github", "https://github.com/", "GitHub"},
    {"figma", "https://figma.com/", "Figma"},
    {"spotify", "https://open.spotify.com/", "Spotify"},
    {"youtube", "https://youtube.com/", "YouTube"},
};

bool PrefWritable(const PrefService* prefs, const char* path) {
  const auto* pref = prefs ? prefs->FindPreference(path) : nullptr;
  return pref && pref->IsUserModifiable();
}

// Scoped to these contents, including across a reload of the setup window.
struct WelcomeCompletion : base::SupportsUserData::Data {
  explicit WelcomeCompletion(base::OnceClosure action) : finish(std::move(action)) {}
  base::OnceClosure finish;
};
const char kWelcomeCompletionKey = 0;

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
// Stripe's page for a Crescent Cloud plan, in a small window of its own beside Welcome. When Stripe sends the person back to the accounts service
// (HostedCheckoutResult) the window closes. `ended` runs once: "paid", "cancelled", or "closed" when the person closed the window. "paid" is only what Stripe's
// return page says; Welcome goes on when the accounts service reports the plan. Destroying this leaves the window open: a payment may be under way in it.
class CheckoutWindow : public content::WebContentsObserver {
 public:
  CheckoutWindow(BrowserWindowInterface* window, content::WebContents* page, std::string choice, base::OnceCallback<void(std::string)> ended)
      : content::WebContentsObserver(page), window_(window->GetWeakPtr()), choice_(std::move(choice)), ended_(std::move(ended)) {}

  // The same account's page for the same plan is still open: brought forward rather than opened twice.
  bool Show(std::string_view choice) {
    if (!web_contents() || choice != choice_ || !InOwnWindow()) return false;
    window_->GetWindow()->Activate();
    return true;
  }
  // Another page takes its place. For another plan the accounts service has ended this one already; for another account it must not stay open to be paid by mistake.
  void Discard() {
    ended_.Reset();
    CloseWindow();
  }

 private:
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || !navigation->HasCommitted() || navigation->IsErrorPage()) return;
    const std::string_view result = cloud::HostedCheckoutResult(navigation->GetURL(), cloud::CloudAccount::ServiceOrigin());
    if (result.empty()) return;
    // Posted: the page cannot go while its navigation is finishing.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&CheckoutWindow::End, weak_.GetWeakPtr(), std::string(result), /*close=*/true));
  }
  void WebContentsDestroyed() override {
    // Posted for the same reason; the window may still be closing.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&CheckoutWindow::End, weak_.GetWeakPtr(), "closed", /*close=*/false));
  }
  void End(std::string result, bool close) {
    if (!ended_) return;
    auto ended = std::move(ended_);
    if (close) CloseWindow();
    std::move(ended).Run(std::move(result));  // may destroy this
  }
  // "Open in <Space>" moves the page into a main window, which is the person's and is never closed here.
  bool InOwnWindow() const {
    return window_ && IsQuickWindow(window_.get()) && window_->GetTabStripModel()->GetIndexOfWebContents(web_contents()) != TabStripModel::kNoTab;
  }
  void CloseWindow() {
    if (web_contents() && InOwnWindow()) window_->GetWindow()->Close();
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  const std::string choice_;
  base::OnceCallback<void(std::string)> ended_;
  base::WeakPtrFactory<CheckoutWindow> weak_{this};
};
#endif

class WelcomeHandler : public content::WebUIMessageHandler {
 public:
  WelcomeHandler() = default;
  WelcomeHandler(const WelcomeHandler&) = delete;
  WelcomeHandler& operator=(const WelcomeHandler&) = delete;
  ~WelcomeHandler() override = default;

  void RegisterMessages() override {
    // Welcome runs in the Profile that setup imports into: a reservation left by an import the browser quit in is rolled back first (crescent/import_in_place_gate.h).
    RecoverInPlaceImport(profile());
    auto add = [this](const char* name, void (WelcomeHandler::*method)(const base::ListValue&)) {
      web_ui()->RegisterMessageCallback(
          name, base::BindRepeating(&WelcomeHandler::Receive, base::Unretained(this), method));
    };
    add("emailAuth", &WelcomeHandler::EmailAuth);
    add("socialAuth", &WelcomeHandler::SocialAuth);
    add("cancelSocialAuth", &WelcomeHandler::CancelSocialAuth);
    add("refreshSocialProviders", &WelcomeHandler::RefreshSocialProviders);
    add("accountSetup", &WelcomeHandler::AccountSetup);
    add("cloudEntitlement", &WelcomeHandler::CloudEntitlement);
    add("openCloudCheckout", &WelcomeHandler::OpenCloudCheckout);
    add("macSyncChoice", &WelcomeHandler::MacSyncChoice);
    add("pullFacts", &WelcomeHandler::PullFactsMessage);
    add("pullTryAgain", &WelcomeHandler::PullTryAgainMessage);
    add("pullOpenNow", &WelcomeHandler::PullOpenNowMessage);
    add("hubRoutes", &WelcomeHandler::HubRoutes);
    add("getState", &WelcomeHandler::GetState);
    add("getAppearance", &WelcomeHandler::GetAppearance);
    add("getGuide", &WelcomeHandler::GetGuide);
    add("getLiveFacts", &WelcomeHandler::GetLiveFacts);
    add("addSpaces", &WelcomeHandler::AddSpaces);
    add("seedFavorites", &WelcomeHandler::SeedFavorites);
    add("setMode", &WelcomeHandler::SetMode);
    add("setLayout", &WelcomeHandler::SetLayout);
    add("editTheme", &WelcomeHandler::EditTheme);
    add("setTheme", &WelcomeHandler::SetTheme);
    add("detectSources", &WelcomeHandler::Detect);
    add("previewSources", &WelcomeHandler::Preview);
    add("openImport", &WelcomeHandler::OpenImport);
    add("getImportProgress", &WelcomeHandler::ImportProgress);
    add("importSheetOpen", &WelcomeHandler::SheetOpen);
    add("getImportedSources", &WelcomeHandler::ImportedSources);
    add("importRuns", &WelcomeHandler::ImportRuns);
    add("setNotifications", &WelcomeHandler::SetNotifications);
    add("setThirdPartyCookies", &WelcomeHandler::SetThirdPartyCookies);
    add("setAdsAndTrackers", &WelcomeHandler::SetAdsAndTrackers);
    add("getDefaultBrowser", &WelcomeHandler::GetDefaultBrowser);
    add("setDefaultBrowser", &WelcomeHandler::SetDefaultBrowser);
    add("localNetworkStatus", &WelcomeHandler::LocalNetworkStatusMessage);
    add("openLocalNetworkSettings", &WelcomeHandler::OpenLocalNetworkSettingsMessage);
    add("defaultBrowserReturned", &WelcomeHandler::DefaultBrowserReturned);
    add("finish", &WelcomeHandler::Finish);
  }
  void OnJavascriptAllowed() override {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (!IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) return;
    if (auto* account = cloud::CloudAccount::ForProfile(profile())) {
      social_providers_ = account->SocialProviders();
      social_provider_subscription_ = account->Subscribe(base::BindRepeating(
          &WelcomeHandler::SocialProvidersChanged, weak_.GetWeakPtr()));
      account->RefreshSocialProviders();
    }
#endif
  }

  void OnJavascriptDisallowed() override {
    weak_.InvalidateWeakPtrs();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    social_provider_subscription_ = {};
    social_providers_.clear();
    if (std::exchange(social_auth_active_, false)) {
      if (auto* account = cloud::CloudAccount::ForProfile(profile())) {
        account->CancelSocialAuth();
      }
    }
#endif
    default_browser_.reset();
    default_browser_waiting_.clear();
  }

 private:
  // Every message starts with its callback id. One without it comes from no
  // page of ours and is ignored; the handlers read args[0] as it is.
  void Receive(void (WelcomeHandler::*method)(const base::ListValue&), const base::ListValue& args) {
    if (!args.empty()) (this->*method)(args);
  }
  Profile* profile() { return Profile::FromWebUI(web_ui()); }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // The account Welcome's sync steps go by: this Profile's own, except for a Profile that is not signed in itself on a Mac where another Profile is and the Mac syncs through that account (an
  // Add Profile…/Add Profile): it uses that Profile's account, as the signed-in Profile does, and is never offered a sign-in of its own (mac_sync_policy.h: ProfileAccountLine).
  cloud::CloudAccount* SyncAccount() {
    auto* own = cloud::CloudAccount::ForProfile(profile());
    auto* sync = crescent::mac_sync::MacSync::Get();
    if (own && sync->AccountLineFor(profile()) != crescent::mac_sync::ProfileAccountLine::kOwn) {
      if (auto* main = cloud::CloudAccount::ForProfile(sync->AccountProfile())) return main;
    }
    return own;
  }
#endif
  PrefService* prefs() { return profile()->GetPrefs(); }
  BrowserWindowInterface* browser() {
    auto* tab = tabs::TabInterface::MaybeGetFromContents(web_ui()->GetWebContents());
    return tab ? tab->GetBrowserWindowInterface() : nullptr;
  }
  void Resolve(const base::Value& id, base::Value value) {
    ResolveJavascriptCallback(id, value);
  }

  WelcomeCompletion* standalone() {
    return static_cast<WelcomeCompletion*>(web_ui()->GetWebContents()->GetUserData(&kWelcomeCompletionKey));
  }

  void EditTheme(const base::ListValue& args) {
    AllowJavascript();
    if (!profile()->IsRegularProfile() || !ThemePrefsWritable(prefs())) {
      Resolve(args[0], base::Value(State()));
      return;
    }
    ShowProfileThemeEditor(profile(), web_ui()->GetWebContents()->GetTopLevelNativeWindow(),
        base::BindOnce(&WelcomeHandler::GetState, weak_.GetWeakPtr(), args.Clone()));
  }

  bool MayImport() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    // A computer that may join a library imports only once its account says so (never into a Profile the library is about to fill).
    if (crescent::sync_client::MayJoin()) {
      auto* account = SyncAccount();
      return account && account->MayInitializeLocally();
    }
#endif
    return true;
  }

  base::DictValue AccountSetupResult(std::string state) {
    base::DictValue result;
    // The Recovery Kit file just written: its name and the folder's name, to say where it went. (Never the path.)
    if (state == "kitDownloaded" && !kit_download_path_.empty()) {
      result.Set("kitFile", kit_download_path_.BaseName().AsUTF8Unsafe());
      result.Set("kitFolder", kit_download_path_.DirName().BaseName().AsUTF8Unsafe());
    }
    result.Set("state", std::move(state));
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    auto* account = crescent::sync_client::MayJoin() ? SyncAccount() : nullptr;
    if (!account) return result;
#if CRESCENT_HOSTED_CLIENT
    result.Set("hosted", account->UsesHostedSync());
    // What the window on the other computer shows, while this Mac waits to be let in.
    if (const std::u16string number = account->HostedJoinNumberHere(); !number.empty()) result.Set("hostedNumber", number);
    result.Set("personalHub", account->AccountHasPersonalHub());
    result.Set("hostedFounder", account->IsHostedFounder());
    if (const std::string problem = account->HostedProblem(); !problem.empty())
      result.Set("hostedProblem", std::string(cloud::HostedProblemText(problem)));
    result.Set("hostedAvailable", account->MayChooseHostedSync());
#endif
    result.Set("canRelease", account->CanReleasePendingHost());
    result.Set("canReleaseStart", account->CanReleasePendingHost(/*starting_ok=*/true));
    const auto account_view = account->View();
    if (!account_view.message.empty()) result.Set("message", account_view.message);
    // A refused claim or join: say which reason it is (several signed-in Profiles, another account's saved connection, a saved connection to another Hub, ...), each with its own words.
    if (result.FindString("state") && *result.FindString("state") == "conflict") {
      result.Set("conflict", account->SetupConflictReason());
    }
    // Whether the account is known to have no Hub yet (only then may a refusal go on with just this Mac), and whether this Mac hosts the account's Hub (it is never offered Sign out).
    result.Set("accountHasNoHub", account->AccountHasNoHub());
    result.Set("hostsHub", account->HostsHubHere());
    // Whether Sign out is actually refused here (the last Profile signed in to the Hub's account; a second Profile of the same account may sign out, and then Welcome shows the button).
    result.Set("signOutBlocked", !account->SignOutBlockedText().empty());
    // This Mac still holds the Hub it hosted before (it is not the account's host now), or the Hub that was here was brought back for the account by "Use this Mac as my Hub".
    result.Set("oldHub", account->HasOldHubHere());
    result.Set("reusedHub", account->ReusedOldHub());
    if (account->IsOnboardingHost()) {
      const auto host = phone_sync::PhoneSync::Get()->view();
      result.Set("role", "host");
      // The account service calls this Hub finished (the Recovery Kit was confirmed here): the page never asks for the kit again, and its start has no undo.
      result.Set("hubFinished", account->IsFinishedHost());
      result.Set("recoveryKitAvailable", !host.kit.empty());
      result.Set("recoveryKitSaved", host.recovery_kit_saved);
      if (!host.message.empty()) result.Set("message", host.message);
      else if (!host.error.empty()) result.Set("message", phone_sync::ErrorText(host.error));
      // The code itself, so the Hub start page can say what to do about the ones it knows (SECRETS_UNAVAILABLE: macOS refused the Keychain; the page words it).
      if (!host.error.empty()) result.Set("hubError", host.error);
    } else if (account->HasAccountReplica()) {
      const auto replica = DesktopSyncJoin::Get()->view();
      result.Set("role", "client");
      // This Mac has finished its first full pull from the Hub (persisted): the Hub may be off now, and this Mac can still go on.
      result.Set("joined", account->ReplicaJoined());
      // What this Mac does with its Hub's library once it has joined (crescent/mac_sync.h): the line under "Your Hub is here." and the one choice for a Profile that has its own library.
      result.Set("macSync", crescent::mac_sync::MacSync::Get()->WelcomeFacts());
      result.Set("routeAvailable", !replica.hosted && !replica.vault.empty() && replica.phase != "pairing" &&
                                      replica.phase != "paused" && replica.phase != "revoked");
      // What the Hub's window shows beside Allow, while it asks about this Mac.
      if (!replica.hosted && replica.phase == "pairing" && !replica.check_number.empty()) result.Set("checkNumber", replica.check_number);
      result.Set("routeVerified", replica.route_verified);
      // A pasted pairing code that the Hub did not take (the state "pairingCode").
      // (PAIRING_DENIED is the Hub's person saying no, which has its own state.)
      if (replica.phase == "idle" && !replica.busy && !replica.error.empty() && replica.error != "PAIRING_DENIED") result.Set("codeRefused", true);
      result.Set("routeError", replica.route_error);
      result.Set("routeBusy", replica.busy);
      if (replica.route_verified && !replica.host.empty() && replica.port > 0) {
        net::IPAddress address;
        const net::IPAddress tailnet(100, 64, 0, 0);
        const bool is_tailnet = address.AssignFromIPLiteral(replica.host) &&
                                net::IPAddressMatchesPrefix(address, tailnet, 10);
        result.Set("endpoint", replica.host + ":" + std::to_string(replica.port));
        result.Set("routeKind", is_tailnet ? "tailscale" : "lan");
      }
    }
#endif
    return result;
  }

  void EmailAuth(const base::ListValue& args) {
    AllowJavascript();
    auto* account = cloud::CloudAccount::ForProfile(profile());
    if (!IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL()) || !account ||
        args.size() != 5 || !args[1].is_string() || !args[2].is_string() ||
        !args[3].is_string() || !args[4].is_string()) {
      Resolve(args[0], base::Value("invalidInput"));
      return;
    }
    account->EmailAuth(args[1].GetString(), args[2].GetString(), args[3].GetString(),
                       args[4].GetString(), base::BindOnce(
        [](base::WeakPtr<WelcomeHandler> self, base::Value id, std::string result) {
          if (self) self->Resolve(id, base::Value(std::move(result)));
        }, weak_.GetWeakPtr(), args[0].Clone()));
  }

  void SocialAuth(const base::ListValue& args) {
    if (!args[0].is_string()) return;
    AllowJavascript();
    auto* contents = web_ui()->GetWebContents();
    const auto* provider = args.size() == 2 ? args[1].GetIfString() : nullptr;
    if (!IsWelcomeURL(contents->GetLastCommittedURL()) || !provider ||
        (*provider != "apple" && *provider != "google" && *provider != "microsoft")) {
      Resolve(args[0], base::Value("invalidInput"));
      return;
    }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (social_auth_active_) {
      Resolve(args[0], base::Value("busy"));
      return;
    }
    if (auto* account = cloud::CloudAccount::ForProfile(profile())) {
      social_auth_active_ = true;
      account->SocialAuth(
          *provider, contents,
          base::BindRepeating(&WelcomeHandler::SocialAuthBrowserOpened, weak_.GetWeakPtr()),
          base::BindOnce(&WelcomeHandler::SocialAuthFinished, weak_.GetWeakPtr(), args[0].Clone()));
      return;
    }
#endif
    Resolve(args[0], base::Value("unavailable"));
  }

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  void SocialAuthBrowserOpened(cloud::SocialAuthBrowserLaunch launch) {
    using Launch = cloud::SocialAuthBrowserLaunch;
    switch (launch) {
      case Launch::kLittleCrescent:
        FireWebUIListener("social-browser-opened", "Little Crescent");
        break;
      case Launch::kLittleArc:
        FireWebUIListener("social-browser-opened", "Little Arc");
        break;
      case Launch::kArcDefault:
        FireWebUIListener("social-browser-opened", "Arc");
        break;
      case Launch::kArcUnconfirmed:
        FireWebUIListener("social-browser-opened", "Arc", true);
        break;
      case Launch::kDefaultBrowser:
        FireWebUIListener("social-browser-opened", "your default browser");
        break;
      case Launch::kFailed:
        break;
    }
  }

  void SocialAuthFinished(base::Value id, std::string result) {
    social_auth_active_ = false;
    Resolve(id, base::Value(std::move(result)));
  }

  void SocialProvidersChanged() {
    auto* account = cloud::CloudAccount::ForProfile(profile());
    if (!account || social_providers_ == account->SocialProviders()) return;
    social_providers_ = account->SocialProviders();
    FireWebUIListener("social-providers-changed", SocialProviderList());
  }
#endif

  base::ListValue SocialProviderList() const {
    base::ListValue providers;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    for (const auto& provider : social_providers_) providers.Append(provider);
#endif
    return providers;
  }

  void CancelSocialAuth(const base::ListValue& args) {
    if (!args[0].is_string()) return;
    AllowJavascript();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (args.size() == 1 && social_auth_active_ &&
        IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) {
      if (auto* account = cloud::CloudAccount::ForProfile(profile())) {
        account->CancelSocialAuth();
        Resolve(args[0], base::Value(true));
        return;
      }
    }
#endif
    Resolve(args[0], base::Value(false));
  }

  void RefreshSocialProviders(const base::ListValue& args) {
    if (!args[0].is_string()) return;
    AllowJavascript();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (args.size() == 1 && IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) {
      if (auto* account = cloud::CloudAccount::ForProfile(profile())) {
        account->RefreshSocialProviders();
        Resolve(args[0], base::Value(true));
        return;
      }
    }
#endif
    Resolve(args[0], base::Value(false));
  }

  // The optional "reach your Hub away from home" route (crescent/hub_routes.h): args are [id, action, provider?, typed address?], action describe | check | off | on. Describing reads this
  // Mac's own interfaces only; nothing is contacted until check. "on" is the switch turned on again (vpn::TurnOn).
  void HubRoutes(const base::ListValue& args) {
    AllowJavascript();
    const auto text = [&](size_t index) { return args.size() > index && args[index].is_string() ? args[index].GetString() : std::string(); };
    const std::string action = text(1);
    auto reply = base::BindOnce([](base::WeakPtr<WelcomeHandler> self, base::Value id, base::DictValue state) {
      if (self) self->Resolve(id, base::Value(std::move(state)));
    }, weak_.GetWeakPtr(), args[0].Clone());
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (!crescent::sync_client::MayJoin() || !IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) {
      std::move(reply).Run(base::DictValue().Set("role", "none"));
      return;
    }
    // "check" also handles automatic checks and retries. The switch sends "on" to enable the route.
    if (action == "check") vpn::Check(text(2), text(3), /*turn_on=*/false, std::move(reply));
    else if (action == "off") vpn::TurnOff(std::move(reply));
    else if (action == "on") vpn::TurnOn(text(2), std::move(reply));
    else vpn::Describe(text(2), std::move(reply));
#else
    std::move(reply).Run(base::DictValue().Set("role", "none"));
#endif
  }

  // Welcome step 11: the choice for a Profile that has Spaces or pins of its own ("merge" is selected by default, "keep" leaves it on this Mac only). Always answers the current facts.
  void MacSyncChoice(const base::ListValue& args) {
    AllowJavascript();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (!crescent::sync_client::MayJoin()) {
      Resolve(args[0], base::Value(base::DictValue()));
      return;
    }
    if (args.size() == 2 && args[1].is_string() && IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) {
      const std::string& choice = args[1].GetString();
      if (choice == "merge" || choice == "keep") {
        auto* window = browser();
        crescent::mac_sync::MacSync::Get()->Choose(choice == "merge" ? crescent::mac_sync::Choice::kMerge : crescent::mac_sync::Choice::kKeep,
                                                   window ? window->GetWeakPtr() : base::WeakPtr<BrowserWindowInterface>());
      }
    }
    Resolve(args[0], base::Value(crescent::mac_sync::MacSync::Get()->WelcomeFacts()));
#else
    Resolve(args[0], base::Value(base::DictValue()));
#endif
  }

  // The first pull (crescent/mac_sync.h, first_pull_policy.h): the last screen of a joining Mac's first-run window. Only that window ever asks; Welcome reopened from Settings never does.
  bool PullPending() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (!crescent::sync_client::MayJoin()) return false;
    return standalone() && crescent::mac_sync::MacSync::Get()->PullPending();
#else
    return false;
#endif
  }
  void PullFactsMessage(const base::ListValue& args) {
    AllowJavascript();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (crescent::sync_client::MayJoin() && standalone() && IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) {
      // A start that comes back to this screen (the browser quit during the pull) has no browser window yet, and it is the first window that starts the account and the sync (settings_services.cc). So they are
      // started here: the windows the pull needs are made by the sync itself. Both do nothing when they run already.
      if (PullPending()) {
        phone_sync::PhoneSync::Get()->StartIfEnabled();
        if (auto* account = cloud::CloudAccount::ForProfile(profile())) account->StartLinking();
      }
      Resolve(args[0], base::Value(crescent::mac_sync::MacSync::Get()->PullFacts()));
      return;
    }
#endif
    Resolve(args[0], base::Value(base::DictValue()));
  }
  void PullTryAgainMessage(const base::ListValue& args) {
    AllowJavascript();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (crescent::sync_client::MayJoin() && standalone() && IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) crescent::mac_sync::MacSync::Get()->PullTryAgain();
#endif
    Resolve(args[0], base::Value(true));
  }
  // "Open the browser now": the pull goes on in the background; the page then finishes setup as it always did.
  void PullOpenNowMessage(const base::ListValue& args) {
    AllowJavascript();
    bool left = false;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (crescent::sync_client::MayJoin() && standalone() && IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) left = crescent::mac_sync::MacSync::Get()->PullOpenNow();
#endif
    Resolve(args[0], base::Value(left));
  }

  void CloudEntitlement(const base::ListValue& args) {
    AllowJavascript();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    auto* account = SyncAccount();
    if (account && IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) {
      account->HostedEntitlement(base::BindOnce([](base::WeakPtr<WelcomeHandler> self, base::Value id, base::DictValue reply) {
        if (self) self->Resolve(id, base::Value(std::move(reply)));
      }, weak_.GetWeakPtr(), args[0].Clone()));
      return;
    }
#endif
    Resolve(args[0], base::Value(base::DictValue().Set("error", "failed")));
  }

  // {plan, interval}: Stripe's page for the signed-in account, in a window of this browser. {manage: true}: the account page in the default browser, for a plan that
  // is already there and needs attention.
  void OpenCloudCheckout(const base::ListValue& args) {
    AllowJavascript();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    auto* account = SyncAccount();
    const auto* choice = args.size() == 2 ? args[1].GetIfDict() : nullptr;
    const auto* plan = choice ? choice->FindString("plan") : nullptr;
    const auto* interval = choice ? choice->FindString("interval") : nullptr;
    if (account && choice && IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) {
      if (choice->FindBool("manage").value_or(false)) {
        platform_util::OpenExternal(cloud::CloudAccount::ServiceOrigin());
        Resolve(args[0], base::Value(base::DictValue().Set("opened", true)));
        return;
      }
      if (plan && interval) {
        // A page is one account's: after signing in to another, the same plan needs a page of its own.
        std::string chosen = account->AccountId() + "/" + *plan + "/" + *interval;
        if (checkout_window_ && checkout_window_->Show(chosen)) {
          Resolve(args[0], base::Value(base::DictValue().Set("opened", true)));
          return;
        }
        account->HostedCheckout(*plan, *interval, base::BindOnce([](base::WeakPtr<WelcomeHandler> self, base::Value id, std::string chosen, GURL page, std::string problem) {
          if (self) self->ShowCheckout(std::move(id), std::move(chosen), page, std::move(problem));
        }, weak_.GetWeakPtr(), args[0].Clone(), std::move(chosen)));
        return;
      }
    }
#endif
    Resolve(args[0], base::Value(base::DictValue().Set("error", "failed")));
  }

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  void ShowCheckout(base::Value id, std::string chosen, const GURL& page, std::string problem) {
    if (problem.empty()) {
      if (checkout_window_) checkout_window_->Discard();
      checkout_window_.reset();
      BrowserWindowInterface* window = OpenQuickWindowForSignIn(profile(), page);
      content::WebContents* contents = window ? window->GetTabStripModel()->GetActiveWebContents() : nullptr;
      if (contents) {
        checkout_window_ = std::make_unique<CheckoutWindow>(window, contents, std::move(chosen),
                                                            base::BindOnce(&WelcomeHandler::CheckoutEnded, weak_.GetWeakPtr()));
      } else {
        problem = "failed";
      }
    }
    base::DictValue answer;
    if (problem.empty()) answer.Set("opened", true);
    else answer.Set("error", problem);
    Resolve(id, base::Value(std::move(answer)));
  }
  void CheckoutEnded(std::string result) {
    checkout_window_.reset();
    cloud::SocialAuthLoopback::ReturnToWindow(web_ui()->GetWebContents()->GetTopLevelNativeWindow());
    if (IsJavascriptAllowed()) FireWebUIListener("cloudCheckoutEnded", result);
  }
#endif

  // "Download Recovery Kit" on the Recovery Kit step: the kit goes into the download folder with no panel (phone_sync::DownloadRecoveryKitFile). It confirms nothing: only Continue does, with
  // 'confirmKit'.
  void DownloadKit(content::WebContents* contents, base::OnceCallback<bool()> still_authorized, cloud::CloudAccount::SetupReply reply) {
    auto done = base::BindOnce([](base::WeakPtr<WelcomeHandler> self, cloud::CloudAccount::SetupReply reply,
                                  phone_sync::KitFileResult result, base::FilePath path) {
      if (self && result == phone_sync::KitFileResult::kSaved) self->kit_download_path_ = path;
      std::move(reply).Run(result == phone_sync::KitFileResult::kSaved ? "kitDownloaded" : "kitFileError");
    }, weak_.GetWeakPtr(), std::move(reply));
    phone_sync::DownloadRecoveryKitFile(contents, std::move(still_authorized), std::move(done));
  }

  void AccountSetup(const base::ListValue& args) {
    AllowJavascript();
    auto reply = base::BindOnce([](base::WeakPtr<WelcomeHandler> self, base::Value id,
                                   std::string state) {
      if (!self) return;
      self->Resolve(id, base::Value(self->AccountSetupResult(std::move(state))));
    }, weak_.GetWeakPtr(), args[0].Clone());
    if (!crescent::sync_client::MayJoin()) {
      auto* account = cloud::CloudAccount::ForProfile(profile());
      if (account) account->Refresh();
      const auto kind = account ? account->View().kind : cloud::AccountView::Kind::kSignedIn;
      std::move(reply).Run(kind == cloud::AccountView::Kind::kLoading ? "loading"
                        : kind == cloud::AccountView::Kind::kSignedOut ? "guest" : "local");
      return;
    }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    auto* account = SyncAccount();
    if (!account || args.size() < 2 || !args[1].is_string()) {
      std::move(reply).Run("unavailable");
      return;
    }
    account->Refresh();
    const std::string& action = args[1].GetString();
    // Reveals the file this window wrote (never a path the page names).
    if (action == "showKit") {
      if (!kit_download_path_.empty() && IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL()))
        platform_util::ShowItemInFolder(profile(), kit_download_path_);
      std::move(reply).Run("kitDownloaded");
      return;
    }
    // The account's library on Crescent Cloud. (Its Recovery Kit is never part of Welcome: Settings offers it.)
    if (action == "cloud") {
      if (!IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) std::move(reply).Run("unavailable");
      else account->OnboardingSetup("cloud", std::move(reply));
      return;
    }
    if (action == "copyKit" || action == "confirmKit" || action == "saveKit" || action == "downloadKit") {
      if (!account->IsOnboardingHost()) {
        std::move(reply).Run("unavailable");
        return;
      }
      auto* hub = phone_sync::PhoneSync::Get();
      if (action == "downloadKit") {
        auto* contents = web_ui()->GetWebContents();
        if (!IsWelcomeURL(contents->GetLastCommittedURL())) {
          std::move(reply).Run("unavailable");
          return;
        }
        // The same authority as the Save panel's: this account's Hub on this Mac is still the one starting up, and the page is still Welcome.
        DownloadKit(contents,
            base::BindOnce([](base::WeakPtr<WelcomeHandler> self) {
              if (!self) return false;
              auto* account = cloud::CloudAccount::ForProfile(self->profile());
              return account && account->IsOnboardingHost() &&
                     IsWelcomeURL(self->web_ui()->GetWebContents()->GetLastCommittedURL());
            }, weak_.GetWeakPtr()),
            std::move(reply));
      } else if (action == "saveKit") {
        auto* contents = web_ui()->GetWebContents();
        if (!IsWelcomeURL(contents->GetLastCommittedURL())) {
          std::move(reply).Run("unavailable");
          return;
        }
        phone_sync::SaveRecoveryKitFile(contents, contents->GetTopLevelNativeWindow(),
            base::BindOnce([](base::WeakPtr<WelcomeHandler> self) {
              if (!self) return false;
              auto* account = cloud::CloudAccount::ForProfile(self->profile());
              return account && account->IsOnboardingHost() &&
                     IsWelcomeURL(self->web_ui()->GetWebContents()->GetLastCommittedURL());
            }, weak_.GetWeakPtr()),
            base::BindOnce([](cloud::CloudAccount::SetupReply reply, phone_sync::KitFileResult result) {
              std::move(reply).Run(result == phone_sync::KitFileResult::kSaved ? "kitFileSaved"
                                  : result == phone_sync::KitFileResult::kCancelled ? "recoveryKit" : "kitFileError");
            }, std::move(reply)));
      } else if (action == "copyKit") {
        const auto host = hub->view();
        if (host.kit.empty()) {
          std::move(reply).Run(host.recovery_kit_saved ? "host" : "unavailable");
          return;
        }
        {
          ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
          writer.MarkAsConfidential();
          writer.WriteText(base::UTF8ToUTF16(host.kit));
        }
        std::move(reply).Run("kitCopied");
      } else {
        hub->ConfirmKitWithReply(base::BindOnce(
            [](base::WeakPtr<WelcomeHandler> self, cloud::CloudAccount::SetupReply reply, bool saved) {
              // The kit is saved: tell the account service now (the next lookup does), not at its next routine check, so that a Mac quit or
              // reopened right after this step is already known to host a finished Hub.
              if (saved && self) {
                if (auto* account = cloud::CloudAccount::ForProfile(self->profile()))
                  account->ScheduleOnboardingCompletion();
              }
              std::move(reply).Run(saved ? "host" : "recoveryKit");
            }, weak_.GetWeakPtr(), std::move(reply)));
      }
      return;
    }
    if (action == "pairCode") {
      const std::string* code = args.size() == 3 ? args[2].GetIfString() : nullptr;
      if (!code || !IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) std::move(reply).Run("unavailable");
      else account->PairWithCode(*code, std::move(reply));
      return;
    }
    if (action == "retry" || action == "verifyRoute") {
      const std::string* endpoint = args.size() == 3 ? args[2].GetIfString() : nullptr;
      if (action == "verifyRoute" && (!endpoint || endpoint->empty())) {
        std::move(reply).Run("hubOffline");
        return;
      }
      if (action == "retry") account->AskToJoinAgain();  // (a Mac that was turned away has its pairing already, so before either way on)
      if (account->HasAccountReplica()) {
        account->RetryOnboardingRoute(endpoint ? *endpoint : std::string(), std::move(reply));
      } else if (action == "retry") {
        account->OnboardingSetup("lookup", std::move(reply));
      } else {
        std::move(reply).Run("unavailable");
      }
      return;
    }
    if (action == "settings") {
      if (browser()) ShowCrescentSettings(browser());
      std::move(reply).Run("settings");
      return;
    }
    if ((action == "release" || action == "releaseStart" || action == "retireOldHub" || action == "signOut" || action == "rejoin") &&
        !IsWelcomeURL(web_ui()->GetWebContents()->GetLastCommittedURL())) {
      std::move(reply).Run("unavailable");
      return;
    }
    account->OnboardingSetup(action == "initialized" ? "lookup" : action, std::move(reply));
#endif
  }

  bool CloudCheckoutAvailable() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    auto* account = SyncAccount();
    return account && account->HostedAvailable();
#else
    return false;
#endif
  }
  bool ImportAvailable() {
    return base::FeatureList::IsEnabled(kBrowserImportPreview) &&
           profile()->IsRegularProfile() &&
           !prefs()->GetBoolean(prefs::kForceEphemeralProfiles);
  }
  bool SystemNotificationsAvailable() {
#if BUILDFLAG(IS_MAC)
    return base::FeatureList::IsEnabled(features::kSystemNotifications);
#else
    return false;
#endif
  }
  std::string NotificationDefault() {
    auto* map = HostContentSettingsMapFactory::GetForProfile(profile());
    switch (map->GetDefaultContentSetting(ContentSettingsType::NOTIFICATIONS)) {
      case CONTENT_SETTING_ALLOW: return "allow";
      case CONTENT_SETTING_BLOCK: return "block";
      default: return "ask";
    }
  }
  bool ThirdPartyCookiesBlocked() {
    return prefs()->GetInteger(prefs::kCookieControlsMode) ==
           static_cast<int>(content_settings::CookieControlsMode::kBlockThirdParty);
  }

  // The browser-wide ads and trackers switch: policy locks it, else every change goes to settings.toml (crescent/file_settings.h).
  FileSettings::RowState AdsRow() {
    return FileSettings::Get().Row(kBlockAdsAndTrackersPref, g_browser_process->local_state());
  }

  base::DictValue Privacy() {
    const auto* local = g_browser_process->local_state();
    const bool ads_available = profile()->IsRegularProfile() && ContentBlockingAvailable(profile());
    return base::DictValue()
        .Set("adsAvailable", ads_available)
        .Set("adsBlocked", AdsAndTrackersBlocked(local))
        // The switch writes settings.toml (created on the first change); it is off when that file can't be changed, and the note says why (the same words as Settings).
        .Set("adsWritable", ads_available && AdsRow().writable)
        .Set("adsNote", ads_available ? base::UTF16ToUTF8(AdsRow().note) : std::string())
        .Set("cookiesWritable", profile()->IsRegularProfile() &&
                                PrefWritable(prefs(), prefs::kCookieControlsMode));
  }

  bool MaySeedLibrary() {
    return profile()->IsRegularProfile() && !prefs()->GetBoolean(kOnboardingCompletedPref) &&
           !prefs()->GetBoolean(prefs::kForceEphemeralProfiles) &&
           HasWritableWorkspaceRegistry(prefs()) && MayImport();
  }

  base::ListValue FavoriteIds() {
    base::ListValue ids;
    if (!profile()->IsRegularProfile()) return ids;
    std::set<std::string, std::less<>> hosts;
    if (auto* window = browser()) {
      for (auto* tab : *window->GetTabStripModel()) {
        auto* contents = tab->GetContents();
        if (!tab->IsPinned() || !IsFavorite(contents)) continue;
        const GURL address = SavedURL(contents);
        if (address.SchemeIs(url::kHttpsScheme)) hosts.emplace(address.host());
      }
    }
    if (const auto retained = RetainedProfilePins(profile())) {
      for (const auto& pin : *retained) {
        const GURL address(pin.url);
        if (pin.favorite && address.SchemeIs(url::kHttpsScheme)) hosts.emplace(address.host());
      }
    }
    for (const auto& choice : kFavoriteChoices)
      if (hosts.contains(GURL(choice.url).host())) ids.Append(choice.id);
    return ids;
  }

  // The effective binding as shown in Settings; empty when unbound.
  std::u16string Shortcut(int command) {
    if (const auto chosen = ChosenShortcut(g_browser_process->local_state(), command)) {
      return *chosen ? (*chosen)->GetShortcutText() : std::u16string();
    }
    ui::Accelerator accelerator;
#if BUILDFLAG(IS_MAC)
    if (GetMacSettingsShortcut(command, &accelerator)) return accelerator.GetShortcutText();
    // Hidden-table shortcut (global_keyboard_shortcuts_mac.mm): the registry's first key.
    if (command == kSplitRightCommandBarCommand) {
      if (const auto keys = DefaultKeysFor(command); !keys.empty()) return keys.front().GetShortcutText();
    }
#endif
    if (auto* window = browser()) {
      auto* view = BrowserView::GetBrowserViewForBrowser(window);
      if (view && view->GetAccelerator(command, &accelerator)) return accelerator.GetShortcutText();
    }
    return {};
  }

  base::DictValue AppearanceState() {
    const auto* mode_pref = prefs()->FindPreference(kAppearanceModePref);
    const bool dark = ui::NativeTheme::GetInstanceForNativeUi()->preferred_color_scheme() ==
                      ui::NativeTheme::PreferredColorScheme::kDark;
    const ThemeTokens colors = ResolveThemeForDisplay(ReadThemeSettings(prefs()), dark);
    const ThemeRef chosen = ReadTheme(prefs());
    return base::DictValue()
        .Set("preview", base::DictValue()
            .Set("top", themecolor::ToHex(colors.sidebar_top))
            .Set("bottom", themecolor::ToHex(colors.sidebar_bottom))
            .Set("middle", themecolor::A(colors.sidebar_middle) ? themecolor::ToHex(colors.sidebar_middle) : std::string())
            .Set("text", themecolor::ToHex(colors.tab_text))
            .Set("selected", themecolor::ToHex(colors.tab_selected))
            .Set("ink", themecolor::ToHex(colors.tab_selected_text))
            .Set("accent", themecolor::ToHex(colors.accent))
            // The rest of the resolved look, so the Appearance preview can
            // draw the same sidebar, toolbar and page card the window will.
            .Set("theme", ThemeId(colors.theme))
            .Set("dark", colors.dark)
            .Set("fill", colors.sidebar_fill == SidebarFill::kFacets ? "facets" : "gradient")
            .Set("texture", SidebarTextureId(colors.texture))
            .Set("toolbarStyle", colors.toolbar_style == ToolbarStyle::kHidden ? "hidden"
                                 : colors.toolbar_style == ToolbarStyle::kTitle ? "title" : "standard")
            .Set("frame", themecolor::ToHex(colors.frame))
            .Set("toolbar", themecolor::ToHex(colors.toolbar))
            .Set("omnibox", themecolor::ToHex(colors.omnibox))
            .Set("textDim", themecolor::ToHex(colors.text_dim))
            .Set("icon", themecolor::ToHex(colors.icon))
            .Set("separator", themecolor::ToHex(colors.separator))
            .Set("hover", themecolor::ToHex(colors.tab_hover))
            .Set("pageBar", themecolor::ToHex(colors.page_bar))
            .Set("pageBarText", themecolor::ToHex(colors.page_bar_text))
            .Set("glow", themecolor::ToHex(colors.glow))
            .Set("glowAlpha", static_cast<int>(themecolor::A(colors.glow)))
            .Set("grain", colors.grain_alpha)
            .Set("inset", colors.content_inset)
            .Set("radius", colors.content_radius))
        .Set("mode", AppearanceModeName(ReadAppearanceMode(prefs())))
        .Set("modeWritable", mode_pref && mode_pref->IsUserModifiable())
        // Set in settings.toml: the buttons are off, and this says why (the same words as Settings).
        .Set("modeNote", base::UTF16ToUTF8(FileSettings::Get().Row(kAppearanceModePref).note))
        .Set("theme", chosen.id)
        // A theme of the person's own is called by its own name, not by its rules'.
        .Set("themeName", chosen.built_in() ? std::u16string() : ThemeName(chosen))
        .Set("themeOptions", ThemeOptions())
        .Set("themeWritable", ThemePrefsWritable(prefs()));
  }

  base::DictValue State() {
    base::ListValue shortcuts;
    for (const auto& [command, label] : std::vector<std::pair<int, const char*>>{
             {kCommandBarCommand, "Command bar"},
             {IDC_WINDOW_PIN_TAB, "Pin or unpin (stash)"},
             {kSplitRightCommandBarCommand, "Split right"},
             {kCopyCleanURLCommand, "Copy URL"},
             {kToggleSidebarCommand, "Show or hide the sidebar"}}) {
      const auto keys = Shortcut(command);
      if (keys.empty()) continue;  // Only bindings that exist in this build.
      shortcuts.Append(base::DictValue().Set("label", label).Set("keys", keys));
    }
    auto* window = browser();
    auto* tabs = window ? tabs::VerticalTabStripStateController::From(window) : nullptr;
    return AppearanceState()
        .Set("layout", prefs()->GetBoolean(prefs::kVerticalTabsEnabled) ? "sidebar" : "top")
        .Set("standalone", standalone() != nullptr)
        .Set("socialAuthAvailable", profile()->IsRegularProfile() && (BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)))
        // Crescent Cloud is offered only where this browser can sync through it.
        .Set("cloudCheckoutAvailable", CloudCheckoutAvailable())
        // The page's gates for the Local Network check and the 7-day default-browser trial (docs/plans/onboarding-cloud-checkout.md).
        .Set("localNetworkStatusAvailable", BUILDFLAG(IS_MAC))
        .Set("defaultBrowserTrialAvailable", profile()->IsRegularProfile() && BUILDFLAG(IS_MAC))
        .Set("socialProviders", SocialProviderList())
        .Set("layoutAvailable", profile()->IsRegularProfile() && (tabs || standalone()) &&
                                PrefWritable(prefs(), prefs::kVerticalTabsEnabled))
        // Where this browser has no sync yet, Welcome leaves the account and Hub steps out.
        .Set("syncAvailable", phone_sync::PhoneSyncAvailable())
        // And where it can only join one, the steps that join.
        .Set("joinAvailable", crescent::sync_client::MayJoin())
        // Where no Crescent Cloud plan is sold, page 2 offers the Hub and no plans.
        .Set("cloudPlansSold", cloud::MayBuyCloudPlan())
        .Set("importAvailable", ImportAvailable())
        .Set("favoritesAvailable", MaySeedLibrary())
        .Set("favoriteIds", FavoriteIds())
        .Set("privacy", Privacy())
        .Set("notifications", base::DictValue()
                                  .Set("optedIn", prefs()->GetBoolean(kOnboardingNotificationsPref))
                                  .Set("system", SystemNotificationsAvailable())
                                  .Set("default", NotificationDefault()))
        .Set("thirdPartyCookiesBlocked", ThirdPartyCookiesBlocked())
        .Set("completed", prefs()->GetBoolean(kOnboardingCompletedPref))
        .Set("pull", PullPending())
        .Set("shortcuts", std::move(shortcuts))
        .Set("spaces", Spaces())
        .Set("spacesState", SpacesState())
        .Set("spaceSuggestions", SpaceSuggestions())
        .Set("spaceIcons", SpaceIcons())
        .Set("spaceLooks", SpaceLooks());
  }

  // "writable"; "managed" by a policy; or "unavailable": a private or Guest
  // window, or a registry this build can't read (then the browser shows no
  // Spaces either).
  std::string SpacesState() {
    if (!profile()->IsRegularProfile()) return "unavailable";
    const auto* preference = prefs()->FindPreference(kWorkspaceRegistryPref);
    if (preference && !preference->IsUserModifiable()) return "managed";
    return HasWritableWorkspaceRegistry(prefs()) ? "writable" : "unavailable";
  }

  // The Profile's Spaces as the sidebar shows them: an empty registry gets
  // its first Space when a window opens, so it is listed as that Space. A
  // Space still being drafted in a Create Space panel isn't listed.
  base::ListValue Spaces() {
    base::ListValue list;
    if (SpacesState() != "writable") return list;
    auto registry = prefs()->GetDict(kWorkspaceRegistryPref).Clone();
    if (!InitializeWorkspaceRegistry(registry)) return list;
    for (const auto& value : *registry.FindList("spaces")) {
      const auto& record = value.GetDict();
      if (IsDraftSpace(record)) continue;
      base::DictValue entry;
      entry.Set("name", *record.FindString("name"));
      entry.Set("icon", SpaceIcon(record));
      // The colour of its own look, when it has one of the theme's.
      const ThemeRef theme = ReadTheme(prefs());
      if (const std::string preset = SpaceLookPreset(record, theme); !preset.empty())
        entry.Set("look", preset);
      list.Append(std::move(entry));
    }
    return list;
  }
  // The colours a Space can be given in this step: the Profile's theme's.
  base::ListValue SpaceLooks() {
    base::ListValue list;
    for (const SpaceLookChoice& choice : SpaceLookChoices(ReadTheme(prefs()))) {
      base::DictValue entry;
      entry.Set("id", choice.id);
      entry.Set("name", choice.name);
      entry.Set("primary", themecolor::ToHex(choice.primary));
      if (choice.secondary) entry.Set("secondary", themecolor::ToHex(choice.secondary));
      list.Append(std::move(entry));
    }
    return list;
  }
  static base::ListValue SpaceSuggestions() {
    base::ListValue list;
    for (const auto& suggestion : kSuggestedSpaces)
      list.Append(base::DictValue().Set("name", suggestion.name).Set("icon", suggestion.icon));
    return list;
  }
  static base::ListValue SpaceIcons() {
    base::ListValue list;
    for (const auto icon : kOnboardingSpaceIcons) list.Append(icon);
    return list;
  }

  // The Spaces step's choices, added in one write. Anything invalid changes
  // nothing and is reported back ("managed", "unavailable", "full" or
  // "invalid"); names the Profile already had come back as skipped.
  void AddSpaces(const base::ListValue& args) {
    AllowJavascript();
    if (args.size() < 2 || !args[1].is_list()) {
      RejectJavascriptCallback(args[0], base::Value("invalid"));
      return;
    }
    std::vector<NewSpace> spaces;
    for (const auto& value : args[1].GetList()) {
      const auto* entry = value.GetIfDict();
      const auto* name = entry ? entry->FindString("name") : nullptr;
      const auto* icon = entry ? entry->FindString("icon") : nullptr;
      const auto* look = entry ? entry->FindString("look") : nullptr;
      if (!name) {
        RejectJavascriptCallback(args[0], base::Value("invalid"));
        return;
      }
      spaces.push_back({base::UTF8ToUTF16(*name), icon ? base::UTF8ToUTF16(*icon) : std::u16string(),
                        look ? *look : std::string()});
    }
    if (!MayImport()) {
      RejectJavascriptCallback(args[0], base::Value("unavailable"));
      return;
    }
    if (const std::string state = SpacesState(); state != "writable") {
      RejectJavascriptCallback(args[0], base::Value(state));
      return;
    }
    auto registry = prefs()->GetDict(kWorkspaceRegistryPref).Clone();
    const AddSpacesResult result = AddOnboardingSpaces(registry, spaces, ReadThemeSettings(prefs()));
    if (result.error != AddSpacesError::kNone) {
      RejectJavascriptCallback(args[0], base::Value(result.error == AddSpacesError::kFull ? "full" : "invalid"));
      return;
    }
    prefs()->SetDict(kWorkspaceRegistryPref, std::move(registry));
    if (auto* window = browser()) RefreshSpaces(window, /*follow_active=*/false);
    base::ListValue skipped;
    for (const auto& name : result.skipped) skipped.Append(name);
    Resolve(args[0], base::Value(base::DictValue()
                                     .Set("state", State())
                                     .Set("skipped", std::move(skipped))));
  }

  void SeedFavorites(const base::ListValue& args) {
    AllowJavascript();
    std::vector<WelcomePin> selected;
    std::string_view status = "unavailable";
    if (MaySeedLibrary()) {
      status = "invalid";
      if (args.size() == 2 && args[1].is_list() && args[1].GetList().size() <= std::size(kFavoriteChoices)) {
        std::set<std::string_view> ids;
        for (const auto& entry : args[1].GetList()) {
          if (!entry.is_string()) break;
          const std::string& id = entry.GetString();
          const auto choice = std::ranges::find(kFavoriteChoices, std::string_view(id), &FavoriteChoice::id);
          if (choice == std::end(kFavoriteChoices) || !ids.insert(id).second) break;
          selected.push_back({std::string(choice->url), std::string(choice->title)});
        }
        if (selected.size() == args[1].GetList().size()) {
          favorite_draft_ = std::move(selected);
          status = "ok";
        }
      }
    }
    Resolve(args[0], base::Value(base::DictValue()
        .Set("status", status)
        .Set("added", status == "ok" ? static_cast<int>(favorite_draft_.size()) : 0)));
  }

  void GetAppearance(const base::ListValue& args) {
    AllowJavascript();
    Resolve(args[0], base::Value(AppearanceState()));
  }

  void GetState(const base::ListValue& args) {
    AllowJavascript();
    Resolve(args[0], base::Value(State()));
  }

  void SetMode(const base::ListValue& args) {
    AllowJavascript();
    if (profile()->IsRegularProfile() && args.size() > 1 && args[1].is_string()) {
      if (WriteAppearanceMode(prefs(), ParseAppearanceMode(args[1].GetString())))
        UpdateDockIcon(profile());
    }
    Resolve(args[0], base::Value(State()));
  }

  // Every theme's customizations, normalised (unknown keys and bad values are
  // dropped by ThemeSettingsFromDict).
  base::DictValue ThemeOptions() {
    base::DictValue options;
    for (Theme theme : kAllThemes)
      options.Set(ThemeId(theme), ThemeSettingsToDict(ReadThemeSettings(prefs(), theme)));
    return options;
  }

  // setTheme(id, options): choose a theme and store its customizations.
  void SetTheme(const base::ListValue& args) {
    AllowJavascript();
    if (profile()->IsRegularProfile() && args.size() > 1 && args[1].is_string()) {
      if (auto theme = ParseTheme(args[1].GetString())) {
        ThemeSettings settings = args.size() > 2 && args[2].is_dict()
                                     ? ThemeSettingsFromDict(*theme, &args[2].GetDict())
                                     : ReadThemeSettings(prefs(), *theme);
        settings.prism_mode = ReadAppearanceMode(prefs());
        WriteThemeSettings(prefs(), settings);
      }
    }
    Resolve(args[0], base::Value(State()));
  }

  void SetLayout(const base::ListValue& args) {
    AllowJavascript();
    auto* window = browser();
    auto* tabs = window ? tabs::VerticalTabStripStateController::From(window) : nullptr;
    if (profile()->IsRegularProfile() && PrefWritable(prefs(), prefs::kVerticalTabsEnabled) &&
        args.size() == 2 && args[1].is_string()) {
      const auto& layout = args[1].GetString();
      if (layout == "sidebar" || layout == "top") {
        const bool sidebar = layout == "sidebar";
        if (tabs && prefs()->GetBoolean(prefs::kVerticalTabsEnabled) != sidebar)
          tabs->SetVerticalTabsEnabled(sidebar);
        else if (!tabs && standalone())
          prefs()->SetBoolean(prefs::kVerticalTabsEnabled, sidebar);
      }
    }
    Resolve(args[0], base::Value(State()));
  }

  void Detect(const base::ListValue& args) {
    AllowJavascript();
    if (!MayImport()) {
      Resolve(args[0], base::Value(base::ListValue()));
      return;
    }
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&DetectSources),
        base::BindOnce(&WelcomeHandler::Detected, weak_.GetWeakPtr(), args[0].Clone()));
  }
  void Detected(base::Value id, DetectedSources detected) {
    detected_ = std::move(detected.second);
    Resolve(id, base::Value(std::move(detected.first)));
  }

  // Previews the selected detected sources through the existing read-only
  // reader and the sandboxed import parser (no parsing happens here).
  void Preview(const base::ListValue& args) {
    AllowJavascript();
    preview_callback_ = args[0].Clone();
    preview_queue_.clear();
    preview_results_ = base::ListValue();
    // A key macOS refused is asked for again by a new preview; one it gave
    // is kept for the next preview and the import sheet.
    std::erase_if(keys_, [](const auto& entry) { return entry.second->locked(); });
    if (args.size() > 1 && args[1].is_list() && ImportAvailable() && MayImport()) {
      for (const auto& id : args[1].GetList())
        if (id.is_string() && SourceById(id.GetString())) preview_queue_.push_back(id.GetString());
    }
    ++preview_generation_;
    NextPreview();
  }
  void NextPreview() {
    if (preview_queue_.empty()) {
      Resolve(preview_callback_, base::Value(std::move(preview_results_)));
      preview_results_ = base::ListValue();
      return;
    }
    const auto* source = SourceById(preview_queue_.front());
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&ReadUsualSource, std::string(source->id), KeyFor(*source)),
        base::BindOnce(&WelcomeHandler::SnapshotRead, weak_.GetWeakPtr(), preview_generation_));
  }
  // One key per Keychain item while this page is open, so macOS asks once
  // for Chrome and its Beta and Canary, and not again in the import sheet.
  scoped_refptr<SourceSafeStorage> KeyFor(const ImportSourceInfo& source) {
    if (source.safe_storage.empty()) return nullptr;
    auto& key = keys_[std::string(source.safe_storage)];
    if (!key) key = base::MakeRefCounted<SourceSafeStorage>(source.safe_storage);
    return key;
  }
  void PreviewDone(base::DictValue result) {
    preview_results_.Append(std::move(result));
    preview_queue_.erase(preview_queue_.begin());
    NextPreview();
  }
  base::DictValue PreviewBase() {
    const auto* source = SourceById(preview_queue_.front());
    return base::DictValue().Set("id", std::string(source->id)).Set("name", std::string(source->name));
  }
  void SnapshotRead(int generation, ImportSnapshotBytes bytes) {
    if (generation != preview_generation_ || preview_queue_.empty()) return;
    if (!bytes.error.empty()) {
      PreviewDone(PreviewBase().Set("error", bytes.error));
      return;
    }
    parser_.reset();
    content::ServiceProcessHost::Launch(
        parser_.BindNewPipeAndPassReceiver(),
        content::ServiceProcessHost::Options().WithDisplayName("Crescent import parser").Pass());
    parser_.set_disconnect_handler(base::BindOnce(&WelcomeHandler::ParserFailed,
                                                  weak_.GetWeakPtr(), generation));
    parse_timeout_.Start(FROM_HERE, base::Seconds(30),
                         base::BindOnce(&WelcomeHandler::ParserFailed, weak_.GetWeakPtr(), generation));
    parser_->NormalizeSnapshot(bytes.json, bytes.instance,
                               base::BindOnce(&WelcomeHandler::Parsed, weak_.GetWeakPtr(), generation));
  }
  void ParserFailed(int generation) {
    parse_timeout_.Stop();
    parser_.reset();
    if (generation != preview_generation_ || preview_queue_.empty()) return;
    PreviewDone(PreviewBase().Set("error", "The isolated import parser stopped or timed out. Nothing was imported."));
  }
  void Parsed(int generation, base::DictValue document, const std::string& error) {
    parse_timeout_.Stop();
    parser_.reset();
    if (generation != preview_generation_ || preview_queue_.empty()) return;
    auto result = PreviewBase();
    const auto* profiles = document.FindList("profiles");
    if (!error.empty() || !profiles || profiles->empty()) {
      PreviewDone(std::move(result).Set("error", error.empty() ? "No supported Profiles were found." : error));
      return;
    }
    base::ListValue list;
    EncryptedFiles encrypted;
    bool held = false;
    for (const auto& value : *profiles) {
      const auto* library = value.GetIfDict();
      if (!library || !IsValidImportedLibrary(*library)) continue;
      const auto* name = library->FindString("name");
      const auto* token = library->FindString("source_token");
      const auto* nodes = library->FindList("nodes");
      const auto* spaces = library->FindList("spaces");
      const auto* extensions = library->FindList("extensions");
      const auto* issues = library->FindList("issues");
      if (!name || !token) continue;
      const auto files = FindEncryptedFiles(issues);
      held |= issues && ImportSourceHeldFiles(*issues);
      encrypted.not_read |= files.not_read;
      encrypted.older_copy |= files.older_copy;
      list.Append(base::DictValue()
                      .Set("name", *name)
                      .Set("token", *token)
                      .Set("items", nodes ? static_cast<int>(nodes->size()) : 0)
                      .Set("spaces", spaces ? static_cast<int>(spaces->size()) : 0)
                      .Set("extensions", extensions ? static_cast<int>(extensions->size()) : 0)
                      .Set("issues", issues ? static_cast<int>(issues->size()) : 0)
                      .Set("locked", files.not_read)
                      .Set("olderCopy", files.older_copy));
    }
    const auto* source = SourceById(preview_queue_.front());
    const auto key = KeyFor(*source);
    const auto note = EncryptedFilesNote(*source, key ? key->state() : SourceSafeStorage::State::kNotAsked,
                                         encrypted, "Open the import sheet");
    if (!note.empty()) result.Set("encryptedNote", note);
    // Windows: what the open browser held, such as the tabs it has open.
    if (held)
      result.Set("heldNote", std::string(source->name) +
                                 " is open, so some of its files couldn’t be read. Quit it, then go Back and choose "
                                 "Review import again.");
    PreviewDone(std::move(result).Set("profiles", std::move(list)));
  }

  // Hands off to the native import sheet, which performs the import after the
  // person reviews and confirms it there.
  void OpenImport(const base::ListValue& args) {
    AllowJavascript();
    std::string status = "unavailable";
    auto* window = browser();
    const auto* source = args.size() > 1 && args[1].is_string() ? SourceById(args[1].GetString()) : nullptr;
    if ((window || standalone()) && ImportAvailable() && MayImport()) {
      // From the last (off-thread) detection; no file access on this thread.
      const auto found = source ? detected_.find(std::string(source->id)) : detected_.end();
      // The page's id for this sheet (what becomes of it is recorded under it: importRuns) and its own choices
      // (Profiles by source token, and saved passwords): with Profiles the sheet starts with them and closes
      // itself when the import is saved. Without them the person confirms in the sheet as before.
      std::optional<ImportAutoRun> auto_run;
      if (args.size() > 2 && args[2].is_string() && !args[2].GetString().empty() && args[2].GetString().size() <= 64) {
        ImportAutoRun run;
        run.run = args[2].GetString();
        if (args.size() > 3 && args[3].is_list())
          for (const auto& token : args[3].GetList())
            if (token.is_string() && !token.GetString().empty()) run.tokens.push_back(token.GetString());
        run.passwords = args.size() > 4 && args[4].is_bool() && args[4].GetBool() && source &&
                        ImportOffersPasswords(*source);
        auto_run = std::move(run);
      }
      switch (ShowBrowserImportFor(web_ui()->GetWebContents(), window, source ? std::string(source->name) : std::string(),
                                   found != detected_.end() ? found->second : base::FilePath(),
                                   source ? KeyFor(*source) : nullptr, std::move(auto_run))) {
        case ImportSheetResult::kOpened: status = "opened"; break;
        case ImportSheetResult::kAlreadyOpen: status = "already-open"; break;
        case ImportSheetResult::kRunTaken: status = "run-taken"; break;
        case ImportSheetResult::kUnavailable: break;
      }
    }
    Resolve(args[0], base::Value(status));
  }

  // The sources the import sheet brought something in from for this Profile, wherever the
  // person pointed it (the page's own preview may never have seen that folder), each with
  // what its importer brings (import_sources.h tags): the page skips the Favorites step
  // after an import that brings Favorites.
  void ImportedSources(const base::ListValue& args) {
    AllowJavascript();
    base::ListValue sources;
    for (const auto& id : SourcesImportedThisSession(profile())) {
      const auto* source = FindImportSourceById(id);
      if (!source) continue;
      base::ListValue tags;
      ForEachImportTag(*source, [&](std::string_view tag) { tags.Append(std::string(tag)); });
      sources.Append(base::DictValue().Set("id", id).Set("tags", std::move(tags)));
    }
    Resolve(args[0], base::Value(std::move(sources)));
  }

  // Whether an import sheet is open now: the page opens the next source's sheet only after the last one closed.
  void SheetOpen(const base::ListValue& args) {
    AllowJavascript();
    Resolve(args[0], base::Value(ImportSheetOpen()));
  }

  // What became of the sheets this page opened, by the run ids it gave them (openImport): saved once the import a
  // sheet ran was saved, closed once that sheet is gone. An id no sheet was opened under is not known.
  void ImportRuns(const base::ListValue& args) {
    AllowJavascript();
    base::ListValue result;
    if (args.size() > 1 && args[1].is_list()) {
      for (const auto& run : args[1].GetList()) {
        if (!run.is_string()) continue;
        const auto outcome = ImportRunFor(run.GetString());
        result.Append(base::DictValue()
                          .Set("run", run.GetString())
                          .Set("known", outcome.has_value())
                          .Set("saved", outcome.has_value() && outcome->saved)
                          .Set("closed", outcome.has_value() && outcome->closed)
                          .Set("source", outcome ? outcome->source : std::string())
                          .Set("created", outcome ? static_cast<int>(outcome->created) : 0)
                          .Set("updated", outcome ? static_cast<int>(outcome->updated) : 0));
      }
    }
    Resolve(args[0], base::Value(std::move(result)));
  }

  // Reports which previewed source Profiles are now published Crescent
  // Profiles, from the importer's own journal (crescent.import_jobs).
  void ImportProgress(const base::ListValue& args) {
    AllowJavascript();
    base::ListValue result;
    const auto& jobs = prefs()->GetDict(kJobs);
    auto* manager = g_browser_process->profile_manager();
    if (args.size() > 1 && args[1].is_list() && manager) {
      for (const auto& token : args[1].GetList()) {
        if (!token.is_string()) continue;
        std::string state = "pending";
        std::u16string name;
        double fraction = 0;
        std::string step;
        // The import sheet's current step for this Profile, while it runs.
        if (const auto running = ImportProgressFor(token.GetString())) {
          state = "working";
          fraction = running->fraction;
          step = running->step;
        } else if (const auto* folder = jobs.FindString(token.GetString())) {
          const auto path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(*folder));
          auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
          if (entry && !entry->IsOmitted() && !entry->IsEphemeral()) {
            state = "imported";
            name = entry->GetLocalProfileName();
          } else {
            state = "saving";
          }
        }
        result.Append(base::DictValue()
                          .Set("token", token.GetString())
                          .Set("state", state)
                          .Set("fraction", fraction)
                          .Set("step", step)
                          .Set("profile", base::UTF16ToUTF8(name)));
      }
    }
    Resolve(args[0], base::Value(std::move(result)));
  }

  // On: ask macOS for notification authorization now and make sites ask.
  // Off: leave the defaults alone.
  void SetNotifications(const base::ListValue& args) {
    AllowJavascript();
    const bool on = args.size() > 1 && args[1].is_bool() && args[1].GetBool();
    std::string system = "unchanged";
    prefs()->SetBoolean(kOnboardingNotificationsPref, on);
    if (on) {
      HostContentSettingsMapFactory::GetForProfile(profile())->SetDefaultContentSetting(
          ContentSettingsType::NOTIFICATIONS, CONTENT_SETTING_ASK);
      system = "unavailable";
#if BUILDFLAG(IS_MAC)
      if (SystemNotificationsAvailable() && g_browser_process->notification_platform_bridge() &&
          RequestMacNotificationAuthorization() > 0) {
        system = "requested";
      }
#endif
    }
    Resolve(args[0], base::Value(State().Set("systemRequest", system)));
  }

  void SetThirdPartyCookies(const base::ListValue& args) {
    AllowJavascript();
    const auto* pref = prefs()->FindPreference(prefs::kCookieControlsMode);
    if (profile()->IsRegularProfile() && pref && pref->IsUserModifiable() &&
        args.size() == 2 && args[1].is_bool()) {
      prefs()->SetInteger(prefs::kCookieControlsMode,
                          static_cast<int>(args[1].GetBool()
                                               ? content_settings::CookieControlsMode::kBlockThirdParty
                                               : content_settings::CookieControlsMode::kIncognitoOnly));
    }
    Resolve(args[0], base::Value(State()));
  }

  void SetAdsAndTrackers(const base::ListValue& args) {
    AllowJavascript();
    auto* local = g_browser_process->local_state();
    if (profile()->IsRegularProfile() && ContentBlockingAvailable(profile()) && args.size() == 2 && args[1].is_bool()) {
      // The file's line (created on the first change), then the answer: the file's reload is in by the time the write's answer comes.
      if (const auto* pref = local ? local->FindPreference(kBlockAdsAndTrackersPref) : nullptr; pref && AdsRow().file_controlled) {
        FileSettings::Get().Change(local, kBlockAdsAndTrackersPref, config::PrefValue::Bool(args[1].GetBool()),
            base::BindOnce([](base::WeakPtr<WelcomeHandler> self, base::Value id, std::u16string) {
              if (self) self->Resolve(id, base::Value(self->State()));
            }, weak_.GetWeakPtr(), args[0].Clone()));
        return;
      }
    }
    Resolve(args[0], base::Value(State()));
  }

  // The default-browser switch (crescent/default_browser.h). Results after the
  // first come through the "default-browser-changed" listener, since macOS
  // answers after its own dialog.
  DefaultBrowserStatus& DefaultBrowser() {
    if (!default_browser_)
      default_browser_ = std::make_unique<DefaultBrowserStatus>(
          profile(), base::BindRepeating(&WelcomeHandler::DefaultBrowserChanged,
                                         base::Unretained(this)));
    return *default_browser_;
  }
  // The trial's record, if any (Local State: one per computer, default_browser_trial_prefs.h).
  std::optional<DefaultBrowserTrial> Trial() const {
    return g_browser_process ? ReadDefaultBrowserTrial(g_browser_process->local_state(), TrialNowSeconds()) : std::nullopt;
  }
  // "default", "trial" (the page's name, with `daysLeft`) or what the check says. A trial only shows while Crescent is the default.
  base::DictValue DefaultBrowserInfo() {
    const auto& status = DefaultBrowser();
    const DefaultBrowserText text = status.Text(DefaultBrowserSurface::kWelcome);
    const auto trial = Trial();
    const int64_t now = TrialNowSeconds();
    const TrialPhase phase = TrialPhaseAt(trial, now);
    return base::DictValue()
        .Set("state", DefaultBrowserStateName(DefaultBrowserCheckName(status.check()), phase))
        .Set("daysLeft", phase == TrialPhase::kRunning && status.check() == DefaultBrowserCheck::kDefault ? TrialDaysLeft(trial, now) : 0)
        .Set("detail", DefaultBrowserWelcomeDetail(status.check(), text))
        .Set("offer", text.offer)
        .Set("waiting", status.ask() == DefaultBrowserAsk::kWaiting);
  }
  void DefaultBrowserChanged() {
    if (!IsJavascriptAllowed() || !default_browser_) return;
    if (default_browser_->check() == DefaultBrowserCheck::kChecking) return;
    // The request ended and Crescent is not the default (the person said no to macOS's question): there is no trial to count.
    if (default_browser_->check() == DefaultBrowserCheck::kNotDefault && default_browser_->ask() == DefaultBrowserAsk::kUnchanged && g_browser_process)
      ClearDefaultBrowserTrial(g_browser_process->local_state());
    for (auto& id : std::exchange(default_browser_waiting_, {}))
      Resolve(id, base::Value(DefaultBrowserInfo()));
    FireWebUIListener("default-browser-changed", DefaultBrowserInfo());
  }
  void GetDefaultBrowser(const base::ListValue& args) {
    AllowJavascript();
    if (!default_browser_ || default_browser_->check() == DefaultBrowserCheck::kChecking) {
      default_browser_waiting_.push_back(args[0].Clone());
      DefaultBrowser();
      return;
    }
    Resolve(args[0], base::Value(DefaultBrowserInfo()));
  }
  // macOS asks the person to confirm; Windows opens its Settings. The page may send {mode: "always" | "trial", days}; nothing is "always". With "trial", the
  // previous default browser and the trial's end are written down first, so that the "Keep Crescent as your default browser?" bar can ask when it is over
  // (default_browser_trial.h).
  void SetDefaultBrowser(const base::ListValue& args) {
    AllowJavascript();
    DefaultBrowserMode mode = DefaultBrowserMode::kAlways;
    [[maybe_unused]] int days = kDefaultTrialDays;
    if (args.size() >= 2 && args[1].is_dict()) {
      const base::DictValue& request = args[1].GetDict();
      if (const std::string* word = request.FindString("mode")) mode = ParseDefaultBrowserMode(*word).value_or(DefaultBrowserMode::kAlways);
      if (const std::optional<int> asked = request.FindInt("days")) days = *asked;
    }
#if BUILDFLAG(IS_MAC)
    if (mode == DefaultBrowserMode::kTrial && profile()->IsRegularProfile() && g_browser_process) {
      // LaunchServices blocks: look up the current default browser off the UI thread, then record the trial and ask.
      base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
          base::BindOnce(&CurrentDefaultHttpHandler),
          base::BindOnce(&WelcomeHandler::StartTrial, weak_.GetWeakPtr(), args[0].Clone(), days));
      return;
    }
#endif
    // Already the default, and no trial to end: there is nothing to ask macOS (Welcome's Finish sends this when its Privacy switch is on, whatever it last saw).
    if (mode == DefaultBrowserMode::kAlways && DefaultBrowser().check() == DefaultBrowserCheck::kDefault && !Trial()) {
      Resolve(args[0], base::Value(DefaultBrowserInfo()));
      return;
    }
    // "Always" ends any trial that was running.
    if (g_browser_process) ClearDefaultBrowserTrial(g_browser_process->local_state());
    DefaultBrowser().MakeDefault();
    Resolve(args[0], base::Value(DefaultBrowserInfo()));
  }
  void StartTrial(base::Value id, int days, BrowserHandler previous) {
    if (!IsJavascriptAllowed() || !g_browser_process) return;
    PrefService* local_state = g_browser_process->local_state();
    // Already the default: there is nothing to go back to, so no record (and an earlier record stays as it is).
    if (previous.bundle_id.empty() || !base::EqualsCaseInsensitiveASCII(previous.bundle_id, OwnBundleId())) {
      const int64_t now = TrialNowSeconds();
      WriteDefaultBrowserTrial(local_state, DefaultBrowserTrial{previous.bundle_id, now, now + TrialSecondsFor(days)});
    }
    DefaultBrowser().MakeDefault();
    Resolve(id, base::Value(DefaultBrowserInfo()));
  }

  // Local Network: the page asks after the person's own "Allow access" press (the first probe makes macOS ask), and again when the window is active again.
  void LocalNetworkStatusMessage(const base::ListValue& args) {
    AllowJavascript();
    ProbeLocalNetwork(base::BindOnce(&WelcomeHandler::LocalNetworkAnswered, weak_.GetWeakPtr(), args[0].Clone()));
  }
  void LocalNetworkAnswered(base::Value id, LocalNetworkState state) {
    if (!IsJavascriptAllowed()) return;
    Resolve(id, base::Value(base::DictValue().Set("state", LocalNetworkStateName(state))));
  }
  void OpenLocalNetworkSettingsMessage(const base::ListValue& args) {
    AllowJavascript();
    Resolve(args[0], base::Value(::crescent::OpenLocalNetworkSettings()));
  }
  // The welcome tab's window became active again.
  void DefaultBrowserReturned(const base::ListValue& args) {
    AllowJavascript();
    DefaultBrowser().WindowActivated();
    Resolve(args[0], base::Value(true));
  }

  // Getting Started: the current key bindings it quotes (only those this
  // build has), whether ⌃Tab and Peek are on, and the auto-archive interval.
  void GetGuide(const base::ListValue& args) {
    AllowJavascript();
    base::DictValue keys;
    for (const auto& [id, command] : std::vector<std::pair<const char*, int>>{
             {"commandBar", kCommandBarCommand},
             {"currentURL", kCommandBarCurrentURLCommand},
             {"pin", IDC_WINDOW_PIN_TAB},
             {"clearToday", kClearTodayCommand},
             {"copyURL", kCopyCleanURLCommand},
             {"splitRight", kSplitRightCommandBarCommand},
             {"toggleSidebar", kToggleSidebarCommand}}) {
      const auto text = Shortcut(command);
      if (!text.empty()) keys.Set(id, text);
    }
    // The recent-tab switcher's key is fixed.
#if BUILDFLAG(IS_MAC)
    constexpr char16_t kSwitcher[] = u"⌃Tab";
#else
    constexpr char16_t kSwitcher[] = u"Ctrl+Tab";
#endif
    if (LocalFeatureEnabled(prefs(), kTabSwitcherPref)) keys.Set("switcher", kSwitcher);
    if (LocalFeatureEnabled(prefs(), kPeekShiftClickPref)) keys.Set("peek", u"Shift-click");
    // A pin's link to another site Peeks too, and the Open File key (⌘O by
    // default) keeps either as a tab.
    const auto keep = Shortcut(IDC_OPEN_FILE);
    if (!keep.empty() && (LocalFeatureEnabled(prefs(), kPeekShiftClickPref) ||
                          LocalFeatureEnabled(prefs(), kPeekLeavingPinsPref) ||
                          LocalFeatureEnabled(prefs(), kPeekNewTabsPref)))
      keys.Set("peekTab", keep);
    if (const auto close = Shortcut(IDC_CLOSE_TAB); !close.empty()) keys.Set("closeTab", close);
    std::string_view hub = "local";
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (const auto* account = crescent::sync_client::MayJoin() ? SyncAccount() : nullptr) {
      if (account->IsOnboardingHost()) hub = "host";
      else if (account->IsOnboardingClient()) hub = "client";
    }
#endif
    Resolve(args[0], base::Value(base::DictValue()
                                     .Set("keys", std::move(keys))
                                     .Set("hub", hub)
                                     .Set("syncAvailable", phone_sync::PhoneSyncAvailable())
                                     .Set("joinAvailable", crescent::sync_client::MayJoin())
                                     .Set("archiveHours", EffectiveAutoArchiveHours(prefs()).value_or(0))
                                     .Set("mode", AppearanceModeName(ReadAppearanceMode(prefs())))));
  }

  // Getting Started's last chapter: what the window's real sidebar holds right
  // now (counts only; no names or addresses leave the browser). Pins are the
  // pinned tabs that aren't Favorites; "inFolder" the pins a folder holds;
  // "nested" the folders inside another folder; "splitPanes" the tabs in a split
  // view; "spaces" the Profile's Spaces. `sidebar` is whether this window shows
  // its tabs in the sidebar at all, and `foldersAvailable` whether the sidebar's
  // folders can be used here (a normal window of a Profile whose folder records
  // are valid and writable): without them the folder counts are 0.
  void GetLiveFacts(const base::ListValue& args) {
    AllowJavascript();
    auto* window = browser();
    const bool sidebar = window && prefs()->GetBoolean(prefs::kVerticalTabsEnabled);
    const bool folders_ok = window && window->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
                            !profile()->IsOffTheRecord() && HasWritableWorkspaceRegistry(prefs()) &&
                            HasWritableSidebarFolders(prefs());
    int favorites = 0, pins = 0, in_folder = 0, split_panes = 0;
    if (window) {
      auto* model = window->GetTabStripModel();
      for (auto* tab : *model) {
        auto* page = tab->GetContents();
        if (tab->IsSplit()) ++split_panes;
        if (!tab->IsPinned()) continue;
        if (IsFavorite(page)) {
          ++favorites;
        } else {
          ++pins;
          if (folders_ok && !TabFolder(page).empty()) ++in_folder;
        }
      }
    }
    int folders = 0, nested = 0;
    const base::DictValue& saved = prefs()->GetDict(kSidebarFoldersPref);
    if (const auto* list = folders_ok ? saved.FindList("folders") : nullptr) {
      for (const auto& value : *list) {
        const auto* record = value.GetIfDict();
        if (!record || !record->FindString("id")) continue;
        ++folders;
        const std::string* parent = record->FindString("parent_id");
        if (parent && !parent->empty()) ++nested;
      }
    }
    Resolve(args[0], base::Value(base::DictValue()
                                     .Set("sidebar", sidebar)
                                     .Set("foldersAvailable", folders_ok)
                                     .Set("favorites", favorites)
                                     .Set("pins", pins)
                                     .Set("inFolder", in_folder)
                                     .Set("folders", folders)
                                     .Set("nested", nested)
                                     .Set("splitPanes", split_panes)
                                     .Set("spaces", static_cast<int>(Spaces().size()))));
  }

  void Finish(const base::ListValue& args) {
    AllowJavascript();
    if (!profile()->IsRegularProfile() || !PrefWritable(prefs(), kOnboardingCompletedPref)) {
      Resolve(args[0], base::Value(false));
      return;
    }
    const bool first = !prefs()->GetBoolean(kOnboardingCompletedPref);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    // A Mac that joined a Hub ends setup with the one-time pull of its Hub's Profiles: Finish waits for it (the page shows the pull screen), and nothing of setup is finished before it is done.
    // Welcome reopened from Settings (completed already) and every other Mac are never held.
    if (crescent::sync_client::MayJoin()) {
      if (first && standalone() && crescent::mac_sync::MacSync::Get()->PullHoldsFinish(profile())) {
        Resolve(args[0], base::Value("pull"));
        return;
      }
    }
#endif
    if (first) SeedCrescentWelcomeLibrary(profile(), browser());
    // The layout or imported sources can change after Welcome last checked them.
    // (An import that brought Favorites is remembered in the Profile, so that a restart between the import and here still skips Welcome's own.)
    bool skip_favorites = !prefs()->GetBoolean(prefs::kVerticalTabsEnabled) || ImportBroughtFavorites(profile());
    for (const auto& id : SourcesImportedThisSession(profile())) {
      if (skip_favorites) break;
      if (const auto* source = FindImportSourceById(id))
        ForEachImportTag(*source, [&](std::string_view tag) { skip_favorites |= tag == "Favorites"; });
    }
    if (skip_favorites) {
      favorite_draft_.clear();
    } else if (MaySeedLibrary()) {
      StageWelcomeFavorites(profile(), favorite_draft_, browser());
    }
    if (first && standalone()) OpenCrescentGuideAfterWelcome(profile());
    prefs()->SetBoolean(kOnboardingCompletedPref, true);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (auto* account = cloud::CloudAccount::ForProfile(profile()); account && account->IsOnboardingHost()) {
      prefs()->CommitPendingWrite(base::BindOnce([](base::WeakPtr<Profile> profile) {
        if (!profile) return;
        if (auto* account = cloud::CloudAccount::ForProfile(profile.get()))
          account->ScheduleOnboardingCompletion();
      }, profile()->GetWeakPtr()));
    }
#endif
    Resolve(args[0], base::Value(true));
    if (auto* host = standalone()) {
      if (host->finish) std::move(host->finish).Run();
      return;
    }
    // The first time, the welcome page goes on to Getting Started; after a
    // later visit (Settings › Welcome to Crescent…) it becomes a new tab.
    auto* contents = web_ui()->GetWebContents();
    content::NavigationController::LoadURLParams params(
        first ? GURL(kGuideURL) : GURL(chrome::kChromeUINewTabURL));
    params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
    contents->GetController().LoadURLWithParams(params);
  }

  std::map<std::string, base::FilePath> detected_;  // Found sources' folders, by id.
  std::vector<WelcomePin> favorite_draft_;
  std::vector<std::string> preview_queue_;
  // Source Safe Storage keys by Keychain account (see KeyFor).
  std::map<std::string, scoped_refptr<SourceSafeStorage>> keys_;
  base::ListValue preview_results_;
  base::Value preview_callback_;
  int preview_generation_ = 0;
  mojo::Remote<mojom::BrowserImportParser> parser_;
  base::OneShotTimer parse_timeout_;
  std::unique_ptr<DefaultBrowserStatus> default_browser_;
  std::vector<base::Value> default_browser_waiting_;
  // The Recovery Kit file that "Download Recovery Kit" wrote to the download folder in this window. Only the file's name and folder's name reach the page; "Show in Finder" reveals this path.
  base::FilePath kit_download_path_;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  std::unique_ptr<CheckoutWindow> checkout_window_;
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  bool social_auth_active_ = false;
  std::vector<std::string> social_providers_;
  base::CallbackListSubscription social_provider_subscription_;
#endif
  base::WeakPtrFactory<WelcomeHandler> weak_{this};
};

// --- Controller and config ---------------------------------------------------

// Welcome belongs in its own setup window (the ProfilePicker's first-run window), never in a tab of a browser window. When the main page commits in a tab, that
// tab goes (or, if it is the window's only tab, becomes a new tab page) and the window opens instead: the same path Settings > Connect to your Hub uses. The
// picker's own contents are in no tab strip, so the page that is already in the window is never touched, and the window's page is not a tab, so this cannot loop.
// Getting Started (/guide), the practice page and other addresses of this WebUI stay ordinary tabs. Rules: welcome_window_policy.h.
// --crescent-allow-welcome-tab is for the page-level QA scripts that drive the page as a tab; the app and the two-Mac QA tools never pass it.
constexpr char kAllowWelcomeTabSwitch[] = "crescent-allow-welcome-tab";

class WelcomeTabGuard final : public content::WebContentsObserver {
 public:
  explicit WelcomeTabGuard(content::WebContents* contents) : content::WebContentsObserver(contents) {}

  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (!handle->IsInPrimaryMainFrame() || !handle->HasCommitted() || handle->IsSameDocument() || handle->IsErrorPage()) return;
    const GURL& url = handle->GetURL();
    if (!url.SchemeIs(content::kChromeUIScheme) || url.host() != kOnboardingHost) return;
    const std::string_view path = url.path();
    welcome_window::Facts facts;
    facts.main_welcome_page = welcome_window::IsMainWelcomePath(path.empty() ? path : path.substr(1));
    auto* tab = tabs::TabInterface::MaybeGetFromContents(web_contents());
    facts.in_tab_strip = tab && tab->GetBrowserWindowInterface();
    facts.regular_profile = Profile::FromBrowserContext(web_contents()->GetBrowserContext())->IsRegularProfile();
#if BUILDFLAG(ENABLE_DICE_SUPPORT)
    facts.picker_available = !base::CommandLine::ForCurrentProcess()->HasSwitch(kAllowWelcomeTabSwitch);
#endif
    facts.already_moved = moved_;
    if (!welcome_window::MoveToWindow(facts)) return;
    moved_ = true;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&WelcomeTabGuard::Move, weak_.GetWeakPtr(), tab->GetWeakPtr()));
  }

 private:
  void Move(base::WeakPtr<tabs::TabInterface> tab) {
    if (!tab || !tab->GetBrowserWindowInterface()) return;
    BrowserWindowInterface* browser = tab->GetBrowserWindowInterface();
    TabStripModel* model = browser->GetTabStripModel();
    const int index = model->GetIndexOfTab(tab.get());
    if (index == TabStripModel::kNoTab) return;
    // The window first, so the person never sees setup disappear and nothing take its place.
    ShowCrescentWelcome(browser);
    if (welcome_window::KeepWindowOpen(model->count())) {
      const GURL new_tab(chrome::kChromeUINewTabURL);
      content::NavigationController::LoadURLParams params(new_tab);
      params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
      tab->GetContents()->GetController().LoadURLWithParams(params);
    } else {
      model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
    }
  }

  bool moved_ = false;
  base::WeakPtrFactory<WelcomeTabGuard> weak_{this};
};

class CrescentWelcomeUI : public content::WebUIController {
 public:
  explicit CrescentWelcomeUI(content::WebUI* web_ui)
      : content::WebUIController(web_ui), tab_guard_(web_ui->GetWebContents()) {
    auto* profile = Profile::FromWebUI(web_ui);
    auto* source = content::WebUIDataSource::CreateAndAdd(profile, kOnboardingHost);
    source->SetRequestFilter(base::BindRepeating(&ShouldHandle),
                             base::BindRepeating(&HandleRequest, profile->GetWeakPtr()));
    // Mark canvases and fonts are local; nothing is fetched from the network.
    source->OverrideContentSecurityPolicy(network::mojom::CSPDirectiveName::ImgSrc,
                                          "img-src 'self' data:;");
    source->OverrideContentSecurityPolicy(network::mojom::CSPDirectiveName::FontSrc,
                                          "font-src 'self';");
    source->OverrideContentSecurityPolicy(network::mojom::CSPDirectiveName::MediaSrc,
                                          "media-src 'self';");
    source->OverrideContentSecurityPolicy(network::mojom::CSPDirectiveName::ConnectSrc,
                                          "connect-src 'none';");
    web_ui->AddMessageHandler(std::make_unique<WelcomeHandler>());
  }
  WEB_UI_CONTROLLER_TYPE_DECL();

 private:
  WelcomeTabGuard tab_guard_;
};
WEB_UI_CONTROLLER_TYPE_IMPL(CrescentWelcomeUI)

class CrescentWelcomeUIConfig : public content::DefaultWebUIConfig<CrescentWelcomeUI> {
 public:
  CrescentWelcomeUIConfig()
      : DefaultWebUIConfig(content::kChromeUIScheme, kOnboardingHost) {}
};

}  // namespace

void RegisterCrescentWebUIConfigs(content::WebUIConfigMap& map) {
  map.AddWebUIConfig(std::make_unique<CrescentWelcomeUIConfig>());
  RegisterStartPageWebUIConfig(map);
  RegisterSnapshotWebUIConfigs(map);
}

void AttachWelcomeCompletion(content::WebContents* contents, base::OnceClosure finish) {
  contents->SetUserData(&kWelcomeCompletionKey, std::make_unique<WelcomeCompletion>(std::move(finish)));
}

namespace {
// Activates the tab in `browser` that `matches`, or opens `url` in a new one.
void ShowOnboardingPage(BrowserWindowInterface* browser, const GURL& url,
                        bool (*matches)(const GURL&)) {
  if (!browser || browser->GetProfile()->IsOffTheRecord()) return;
  auto* model = browser->GetTabStripModel();
  for (int i = 0; i < model->count(); ++i) {
    if (matches(model->GetWebContentsAt(i)->GetLastCommittedURL())) {
      model->ActivateTabAt(i);
      return;
    }
  }
  NavigateParams params(browser, url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  Navigate(&params);
}
}  // namespace

void ShowCrescentWelcome(BrowserWindowInterface* browser) {
  if (!browser || !browser->GetProfile()->IsRegularProfile()) return;
#if BUILDFLAG(ENABLE_DICE_SUPPORT)
  ProfilePicker::Show(ProfilePicker::Params::ForFirstRun(browser->GetProfile()->GetPath(), base::DoNothing()));
#else
  ShowOnboardingPage(browser, GURL(kOnboardingURL), &IsWelcomeURL);
#endif
}

void ShowCrescentGuide(BrowserWindowInterface* browser) {
  if (!browser || browser->GetProfile()->IsOffTheRecord()) return;
  auto* model = browser->GetTabStripModel();
  const GURL cover(kGuideURL);
  for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
    auto* contents = model->GetWebContentsAt(i);
    if (SavedURL(contents) == cover) {
      LoadStashed(contents);
      model->ActivateTabAt(i);
      return;
    }
  }
  ShowOnboardingPage(browser, cover, &IsGuideURL);
}

}  // namespace crescent
