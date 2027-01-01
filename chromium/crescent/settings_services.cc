// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/blocking_pack.h"
#include "crescent/boost_engine.h"
#include "crescent/cloud_account.h"
#include "crescent/hooks_browser.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/profile_id_service.h"
#include "crescent/space_menu.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
// Copyright 2026 Crescent Authors. BSD-style license in Chromium's LICENSE.
#include "crescent/page_frame.h"
#include "crescent/import_materializer.h"
#include "crescent/keychain_namespace.h"
#include "crescent/onboarding.h"
#include "crescent/live_folders.h"
#include "crescent/space_theme_editor.h"
#include "crescent/folder_registry.h"
#include "crescent/browser_import.h"
#include "crescent/prism_views.h"
#include "crescent/themes.h"
#include "crescent/archive_elsewhere.h"
#include "crescent/look_sync_browser.h"
#include "crescent/site_icon_sync.h"
#include "crescent/theme_sync_browser.h"
#include "crescent/workspace_commands.h"
#include "crescent/settings_policy.h"
#include "crescent/settings_icons.h"
#include "crescent/quick_window.h"
#include "crescent/settings_features.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/config_service.h"
#include "crescent/use_both.h"
#include "components/input/native_web_keyboard_event.h"
#include "ui/content_accelerators/accelerator_util.h"
#include "crescent/sidebar_commands.h"
#include "chrome/browser/browser_process.h"
#include "build/build_config.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/hosted_move.h"
#include "crescent/plan_end.h"
#include "crescent/plan_end_cover.h"
#include "crescent/hub_move.h"
#endif
#include "crescent/import_in_place_gate.h"
#include "crescent/pin_state.h"
#include "crescent/window_pins.h"
#include "base/functional/bind.h"
#include "base/trace_event/trace_event.h"
#include "base/scoped_observation.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_attributes_storage_observer.h"
#include "base/timer/timer.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/channel_info.h"
#include "chrome/browser/picture_in_picture/auto_picture_in_picture_tab_helper.h"
#include "chrome/browser/picture_in_picture/picture_in_picture_window_manager.h"
#include "components/prefs/pref_change_registrar.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "crescent/mac_sync.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/class_property.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/widget/widget.h"
#include "ui/views/focus/focus_manager.h"
#include "chrome/browser/ui/accelerator_table.h"
#include <map>
#include <optional>

// Register only additional keys. Existing browser keys retain their native
// registration, and BrowserView resolves their current command at dispatch.
class CrescentShortcutRegistration {
 public:
  ~CrescentShortcutRegistration() {
    if (!browser_) return;
    auto* view = BrowserView::GetBrowserViewForBrowser(browser_.get());
    if (!view || !view->GetFocusManager()) return;
    for (const auto& key : registered_)
      view->GetFocusManager()->UnregisterAccelerator(key, view);
  }
  explicit CrescentShortcutRegistration(BrowserWindowInterface* browser) : browser_(browser->GetWeakPtr()) {
    auto* prefs = g_browser_process->local_state();
    if (prefs && prefs->FindPreference(crescent::kShortcutOverrides)) {
      preferences_.Init(prefs);
      preferences_.Add(crescent::kShortcutOverrides, base::BindRepeating(
          &CrescentShortcutRegistration::Update, base::Unretained(this)));
    }
    // A saved keybindings.toml registers its keys and redraws the menus at once.
    file_keys_ = crescent::SubscribeFileKeymap(base::BindRepeating(
        &CrescentShortcutRegistration::Update, base::Unretained(this)));
    QueueUpdate();
  }
  void QueueUpdate() {
    if (pending_) return;
    pending_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&CrescentShortcutRegistration::Update, weak_.GetWeakPtr()));
  }
 private:
  void Update() {
    pending_ = false;
    if (!browser_) return;
    auto* view = BrowserView::GetBrowserViewForBrowser(browser_.get());
    if (!view || !view->GetFocusManager()) return;
    auto* state = g_browser_process->local_state();
    const auto* pref = state ? state->FindPreference(crescent::kShortcutOverrides) : nullptr;
    const auto* value = pref ? pref->GetValue() : nullptr;
    const crescent::FileKeymap& file = crescent::ActiveFileKeymap();
    if (initialized_ && file == applied_file_ && ((!value && !applied_) || (value && applied_ && *value == *applied_))) return;
    for (const auto& key : registered_) view->GetFocusManager()->UnregisterAccelerator(key, view);
    registered_.clear();
    std::vector<ui::Accelerator> wanted;
    if (const auto keys = crescent::ReadShortcutOverrides(state)) {
      for (const auto& item : *keys)
        if (item.accelerator) wanted.push_back(*item.accelerator);
    }
    for (const auto& [accelerator, key] : file.keys)
      if (key.command) wanted.push_back(accelerator);
    for (const auto& accelerator : wanted) {
      if (view->IsAcceleratorRegistered(accelerator)) continue;
      view->GetFocusManager()->RegisterAccelerator(accelerator, ui::AcceleratorManager::kNormalPriority, view);
      registered_.push_back(accelerator);
    }
    // config-status.json names the lines of the file that these choices override.
    crescent::ReportShortcutOverrides(crescent::ConfigService::Get(), state);
    applied_file_ = file;
    applied_ = value ? std::make_optional(value->Clone()) : std::nullopt;
    initialized_ = true;
#if BUILDFLAG(IS_MAC)
    crescent::UpdateMacShortcutMenus();
#endif
  }
  base::WeakPtr<BrowserWindowInterface> browser_;
  PrefChangeRegistrar preferences_;
  std::vector<ui::Accelerator> registered_;
  bool pending_ = false;
  bool initialized_ = false;
  std::optional<base::Value> applied_;
  crescent::FileKeymap applied_file_;
  base::CallbackListSubscription file_keys_;
  base::WeakPtrFactory<CrescentShortcutRegistration> weak_{this};
};
DEFINE_UI_CLASS_PROPERTY_TYPE(CrescentShortcutRegistration*)

class CrescentAutoArchive : public ProfileAttributesStorageObserver, public ProfileManagerObserver {
 public:
  explicit CrescentAutoArchive(BrowserWindowInterface* browser)
      : browser_(browser->GetWeakPtr()) {
    // A first setup that was cut short in the middle of an import into this Profile is put back before anything else reads it (crescent/import_in_place_gate.h).
    crescent::RecoverInPlaceImport(browser->GetProfile());
    preferences_.Init(browser->GetProfile()->GetPrefs());
    preferences_.Add(crescent::kAutomaticPiP, base::BindRepeating(
        &CrescentAutoArchive::UpdateAutomaticPiP, base::Unretained(this)));
    // The Quick Window's global hotkey follows its setting, and is registered once a window of the Profile exists
    // (crescent/quick_window.h).
    preferences_.Add(crescent::kQuickWindowHotkeyPref, base::BindRepeating(
        [](base::WeakPtr<BrowserWindowInterface> window) {
          if (window) crescent::SyncQuickWindowHotkey(window->GetProfile());
        }, browser->GetWeakPtr()));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window) {
          if (window) crescent::SyncQuickWindowHotkey(window->GetProfile());
        }, browser->GetWeakPtr()));
    preferences_.Add(crescent::kAppearanceModePref, base::BindRepeating(
        &CrescentAutoArchive::AppearanceChanged, base::Unretained(this)));
    for (const char* pref : {crescent::kThemePref, crescent::kThemeOptionsPref, crescent::kPageFramePref})
      preferences_.Add(pref, base::BindRepeating(&CrescentAutoArchive::AppearanceChanged,
                                                 base::Unretained(this)));
    // Imported pins become native (unloaded) pins once a window of their
    // Profile exists, and again whenever a new import lands.
    preferences_.Add(crescent::kImportedLibraryPref, base::BindRepeating(
        &CrescentAutoArchive::QueueImportedPins, base::Unretained(this)));
    // Expanding an imported folder creates its pins.
    preferences_.Add(crescent::kSidebarFoldersPref, base::BindRepeating(
        &CrescentAutoArchive::QueueImportedPins, base::Unretained(this)));
    QueueImportedPins();
    // Apply the Profile's theme once the window exists (ThemeService notifies
    // every window, so not during this window's construction).
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<BrowserWindowInterface> browser) {
          if (browser) crescent::ApplyCrescentTheme(browser->GetProfile(), browser.get());
        }, browser_));
    if (auto* manager = g_browser_process->profile_manager()) {
      manager_observation_.Observe(manager);
      attributes_observation_.Observe(&manager->GetProfileAttributesStorage());
    }
    QueueLinkProfileNames();
    timer_.Start(FROM_HERE, base::Minutes(1),
                 base::BindRepeating(&CrescentAutoArchive::Run, base::Unretained(this)));
    // Live Folders follow their feeds; each folder refreshes at most every
    // 30 minutes however many windows its Profile has.
    live_timer_.Start(FROM_HERE, base::Minutes(5), base::BindRepeating(
        [](base::WeakPtr<BrowserWindowInterface> browser) {
          if (browser) crescent::RefreshLiveFolders(browser.get());
        }, browser_));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<BrowserWindowInterface> browser) {
          if (!browser) return;
          crescent::FillLiveFolders(browser.get());
          crescent::RefreshLiveFolders(browser.get());
        }, browser_), base::Seconds(20));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<BrowserWindowInterface> browser) {
          if (browser) crescent::RemoveDraftSpaces(browser.get());
        }, browser_));
    // A window the person opens starts with the pins of the Profile's other
    // window (crescent/window_pins.h), once its first tab is in.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<BrowserWindowInterface> browser) {
          if (!browser) return;
          crescent::FillNewWindowPins(browser.get());
          crescent::MaterializeCrescentWelcomeLibrary(browser.get());
        }, browser_));
  }
 private:
  void QueueImportedPins() {
    // Pin edits rewrite the import record often; coalesce into one check.
    if (imported_pins_queued_) return;
    imported_pins_queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<CrescentAutoArchive> self) {
          if (!self) return;
          self->imported_pins_queued_ = false;
          if (self->browser_) crescent::MaterializeImportedPins(self->browser_.get());
        }, weak_import_.GetWeakPtr()), base::Milliseconds(200));
  }
  bool imported_pins_queued_ = false;
  // A Profile that was left out of the list (a guest, one being set up) and is shown now, or the other way round, changes the names links.toml's rules can name.
  void OnProfileIsOmittedChanged(const base::FilePath&) override { QueueLinkProfileNames(); }
  void OnProfileNameChanged(const base::FilePath& path, const std::u16string&) override {
    QueueLinkProfileNames();
    if (browser_ && path == browser_->GetProfile()->GetPath()) QueueProfileTitle();
  }
  void OnProfileAdded(const base::FilePath&) override {
    QueueLinkProfileNames();
    QueueProfileTitle();
  }
  void OnProfileAdded(Profile*) override {
    QueueLinkProfileNames();
    QueueProfileTitle();
  }
  void OnProfileWasRemoved(const base::FilePath&, const std::u16string&) override {
    QueueLinkProfileNames();
    QueueProfileTitle();
  }
  // links.toml names Profiles (crescent/link_file_routes.h): its rules are told the list again once the storage has its final state.
  void QueueLinkProfileNames() {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&crescent::PublishProfileNamesForLinkRoutes));
  }
  void OnProfileManagerDestroying() override {
    attributes_observation_.Reset();
    manager_observation_.Reset();
  }
  void QueueProfileTitle() {
    // Observe metadata after the cache has the final name; native Profile
    // customization can update it independently of Crescent's rename dialog.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<BrowserWindowInterface> browser) {
          if (!browser) return;
          auto* view = BrowserView::GetBrowserViewForBrowser(browser.get());
          if (!view || !view->GetWidget()) return;
          view->UpdateTitleBar();
          // A focused native customization sheet must not become the
          // browser's persistent accessibility name.
          view->GetWidget()->GetRootView()->GetViewAccessibility().SetName(
              view->GetAccessibleWindowTitleForChannelAndProfile(
                  chrome::GetChannel(), browser->GetProfile()));
        }, browser_));
  }
  void AppearanceChanged() {
    if (!browser_) return;
    crescent::ApplyCrescentTheme(browser_->GetProfile(), browser_.get());
    // A change of settings.toml tells the windows of every Profile, one after another: the Dock icon follows the Profile in front only.
    auto* front = GetLastActiveBrowserWindowInterfaceWithAnyProfile();
    if (!front || front->GetProfile()->GetOriginalProfile() == browser_->GetProfile()->GetOriginalProfile())
      crescent::UpdateDockIcon(browser_->GetProfile());
    // The sidebar backdrop, toolbar visibility and content framing follow the
    // new theme; the colour pipeline repaints through ThemeService.
    if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_.get())) {
      view->InvalidateLayout();
      view->SchedulePaint();
    }
  }
  void UpdateAutomaticPiP() {
    if (!browser_ || crescent::AutomaticPiPEnabled(browser_->GetProfile()->GetPrefs())) return;
    auto* manager = PictureInPictureWindowManager::GetInstance();
    for (auto* tab : *browser_->GetTabStripModel()) {
      auto* helper = AutoPictureInPictureTabHelper::FromWebContents(tab->GetContents());
      if (helper && helper->IsInAutoPictureInPicture() && manager->GetWebContents() == tab->GetContents()) {
        PictureInPictureWindowManager::ExitPictureInPictureSoon();
        return;
      }
    }
  }
  bool Eligible(tabs::TabInterface* tab, int hours, base::Time now) {
    auto* contents = tab->GetContents();
    return crescent::ShouldAutoArchive(hours, tab->GetLastActiveTime(), now,
        tab->IsActivated(), tab->IsPinned(), tab->GetGroup().has_value() || tab->IsSplit(),
        contents->IsCurrentlyAudible() || contents->IsBeingCaptured() ||
            contents->HasPictureInPictureVideo() || contents->HasPictureInPictureDocument(),
        contents->NeedToFireBeforeUnloadOrUnloadEvents(),
        crescent::IsSavablePinURL(contents->GetLastCommittedURL()));
  }
  void Run() {
    if (!browser_ || browser_->GetProfile()->IsOffTheRecord()) return;
    const auto hours = crescent::EffectiveAutoArchiveHours(browser_->GetProfile()->GetPrefs());
    if (!hours || *hours == 0) return;
    auto* model = browser_->GetTabStripModel();
    if (!model || model->closing_all()) return;
    const auto now = base::Time::Now();
    std::vector<base::WeakPtr<tabs::TabInterface>> expired;
    for (auto* tab : *model) if (Eligible(tab, *hours, now)) expired.push_back(tab->GetWeakPtr());
    for (const auto& tab : expired) {
      if (!browser_ || !tab || tab->GetBrowserWindowInterface() != browser_.get()) continue;
      if (Eligible(tab.get(), *hours, now)) {
        crescent::SetAutomaticArchive(tab->GetContents(), true);
        model->CloseWebContents(tab->GetContents(), TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
        // A canceled close must not label a later manual close as automatic.
        if (tab) crescent::SetAutomaticArchive(tab->GetContents(), false);
      }
    }
  }
  base::WeakPtr<BrowserWindowInterface> browser_;
  PrefChangeRegistrar preferences_;
  base::RepeatingTimer timer_;
  base::RepeatingTimer live_timer_;
  base::ScopedObservation<ProfileManager, ProfileManagerObserver> manager_observation_{this};
  base::ScopedObservation<ProfileAttributesStorage, ProfileAttributesStorageObserver> attributes_observation_{this};
  base::WeakPtrFactory<CrescentAutoArchive> weak_import_{this};
};
DEFINE_UI_CLASS_PROPERTY_TYPE(CrescentAutoArchive*)
// A private window has no CrescentAutoArchive; it still follows its
// Profile's page frame (crescent/page_frame.h).
class CrescentPageFrameWatch {
 public:
  explicit CrescentPageFrameWatch(BrowserWindowInterface* browser) : browser_(browser->GetWeakPtr()) {
    preferences_.Init(browser->GetProfile()->GetOriginalProfile()->GetPrefs());
    preferences_.Add(crescent::kPageFramePref, base::BindRepeating(
        &CrescentPageFrameWatch::Changed, base::Unretained(this)));
  }

 private:
  void Changed() {
    if (!browser_) return;
    if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_.get())) {
      view->InvalidateLayout();
      view->SchedulePaint();
    }
  }
  base::WeakPtr<BrowserWindowInterface> browser_;
  PrefChangeRegistrar preferences_;
};
DEFINE_UI_CLASS_PROPERTY_TYPE(CrescentPageFrameWatch*)
namespace crescent {
void UpdateDockIcon(Profile* profile) {
#if BUILDFLAG(IS_MAC)
  auto* state = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!profile || profile->IsOffTheRecord() || !state || !state->FindPreference(kAppIconStyle)) return;
  int style = state->GetInteger(kAppIconStyle);
  if (!IsAppIconStyle(style)) style = kAppIconMatchMode;
  const int code = ResolveAppIconCode(style, ReadAppearanceMode(profile->GetPrefs()));
  static std::optional<int> applied;
  if (applied == code) return;
  applied = code;
  ApplyAppIcon(code);
#endif
}
void PlayInteractionFeedback(Profile* profile, bool reorder) {
  TRACE_EVENT0("views", "Crescent.PlayInteractionFeedback");
#if BUILDFLAG(IS_MAC)
  if (!profile) return;
  const auto [sound, haptic] = InteractionFeedbackOptions(profile->GetPrefs(), reorder);
  if (sound || haptic) PlayMacInteractionFeedback(sound, haptic);
#endif
}
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(CrescentAutoArchive, kAutoArchive)
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(CrescentShortcutRegistration, kShortcutRegistration)
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(CrescentPageFrameWatch, kPageFrameWatch)
}
#if !BUILDFLAG(IS_MAC)
std::vector<ShortcutDefault> GetPlatformShortcutDefaults() {
  std::map<ui::Accelerator, int> keys;
  for (const auto& entry : GetAcceleratorList())
    keys[ui::Accelerator(entry.keycode, entry.modifiers)] = SidebarAcceleratorCommandForWindow(entry.command_id, true);
  for (const auto& [key, command] : std::vector<std::pair<ui::KeyboardCode,int>>{
      {ui::VKEY_C, IDC_COPY}, {ui::VKEY_X, IDC_CUT}, {ui::VKEY_V, IDC_PASTE},
      {ui::VKEY_A, IDC_CONTENT_CONTEXT_SELECTALL}, {ui::VKEY_Z, IDC_CONTENT_CONTEXT_UNDO},
      {ui::VKEY_Y, IDC_CONTENT_CONTEXT_REDO}})
    keys.try_emplace(ui::Accelerator(key, ui::EF_PLATFORM_ACCELERATOR), command);
  std::vector<ShortcutDefault> result;
  for (const auto& [key, command] : keys) result.push_back({command, key});
  return result;
}
std::vector<ui::Accelerator> PlatformShortcutsFor(int command) {
  std::vector<ui::Accelerator> keys;
  ui::Accelerator standard;
  if (GetStandardAcceleratorForCommandId(command, &standard)) keys.push_back(standard);
  for (const auto& entry : GetAcceleratorList())
    if (SidebarAcceleratorCommandForWindow(entry.command_id, true) == command)
      keys.emplace_back(entry.keycode, entry.modifiers);
  return keys;
}
#endif
std::optional<ShortcutPriority> ChosenShortcutPriority(int command, const input::NativeWebKeyboardEvent& event) {
  std::optional<ui::Accelerator> pressed;
  if (event.windows_key_code) {
    pressed = WithHeldFn(ui::GetAcceleratorFromNativeWebKeyboardEvent(event), &event);
  } else {
    pressed = KeyBeingHandled();
  }
  return BoundShortcutPriority(g_browser_process->local_state(), command, pressed);
}
#if !BUILDFLAG(IS_MAC)
ui::Accelerator WithHeldFn(const ui::Accelerator& pressed, const input::NativeWebKeyboardEvent*) { return pressed; }
std::optional<ui::Accelerator> KeyBeingHandled() { return std::nullopt; }
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
void ResumeLibraryMoves(Profile* profile) {
  // A move of the Hub that was under way when the browser stopped is picked up (issue #274): before phone sync starts, so that a Hub that was frozen starts quiet.
  static bool move_resumed = false;
  if (!move_resumed) {
    move_resumed = true;
    crescent::hub_move::HubMove::Get()->Resume();
    // So is a move to or from Crescent Cloud: what it holds still is held before phone sync and the joined computer's rounds start.
    crescent::hosted_move::HostedMove::Get()->Resume();
    // Then what a Crescent Cloud plan that ends asks of this computer (crescent/plan_end.h): the move it finds kept is looked at before any is started.
    crescent::plan_end::PlanEnd::Get()->Start();
    crescent::plan_end::StartCover();
  }
  if (!profile->IsOffTheRecord()) crescent::plan_end::PlanEnd::Get()->WindowOpened(profile);
}
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
// When a Profile's last window closes, what was changed in it is sent now (docs/plans/all-profiles-sync.md, step 2). Only a close makes this: nothing more is done while the browser is quiet.
class LastWindowWatch : public BrowserCollectionObserver {
 public:
  static void Start() {
    static base::NoDestructor<LastWindowWatch> watch;  // lives as long as the browser
    if (watch->browsers_.IsObserving()) return;
    watch->browsers_.Observe(GlobalBrowserCollection::GetInstance());
    phone_sync::WhenClosedProfileIsRead(base::BindRepeating(&LastWindowWatch::SendNow));
  }
  // A Profile that was loaded with no window has one now (crescent/blocking_pack.h).
  void OnBrowserCreated(BrowserWindowInterface* browser) override {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (browser && browser->GetProfile()) crescent::ReleaseBlockingPackFor(browser->GetProfile()->GetPath());
#endif
  }
  void OnBrowserClosed(BrowserWindowInterface* browser) override {
    Profile* profile = browser ? browser->GetProfile() : nullptr;
    if (!profile || !profile->IsRegularProfile() || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return;
    // Once the close is done. A Profile that unloads before or after that is told of when what it last wrote has been read again (phone_sync_collector.h: WhenClosedProfileIsRead).
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&LastWindowWatch::Look, base::Unretained(this), profile->GetPath()), base::Milliseconds(500));
  }

 private:
  friend class base::NoDestructor<LastWindowWatch>;
  LastWindowWatch() = default;
  void Look(base::FilePath path) {
    bool open = false;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      open = open || (window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled() && window->GetProfile()->GetPath() == path);
      return !open;
    });
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!open && manager && manager->GetProfileByPath(path)) SendNow();
  }
  static void SendNow() {
    if (browser_shutdown::HasShutdownStarted() || browser_shutdown::IsTryingToQuit()) return;  // (the next start sends)
    crescent::mac_sync::MacSync::Get()->WindowClosed();
    phone_sync::PhoneSync::Get()->WindowClosed();
  }
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_{this};
};
#endif

void EnsureSettingsServices(BrowserWindowInterface* browser) {
  if (!browser) return;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // Every kind of window and a private one too: a plan that ended covers them all, from the first window of a start.
  ResumeLibraryMoves(browser->GetProfile());
  // Sync starts with the browser: the Profile the account is signed in on is loaded now, whichever Profile this window is of (crescent/cloud_account_policy.h: AccountProfileFolder).
  cloud::CloudAccount::StartAtLaunch();
  LastWindowWatch::Start();
#endif
  if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return;
  // Every regular Profile gets its sync id, or takes it back from its folder's file, as soon as it is loaded (crescent/profile_id_service.h; a no-op after the first call).
  phone_sync::StartProfileIdService();
  // keybindings.toml (once for the browser).
  FollowFileKeybindings(ConfigService::Get());
  // Once for each start, until they have moved: the shortcuts Settings saved before it wrote that file.
  static bool saved_shortcuts_looked_at = false;
  if (!saved_shortcuts_looked_at && ConfigService::Get() && g_browser_process->local_state()) {
    saved_shortcuts_looked_at = true;
    MoveSavedShortcuts(ConfigService::Get(), g_browser_process->local_state());
  }
  EnsureHooksBrowser(browser);
  EnsureSharedQuotes(browser);
  EnsureBoosts(browser);
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (view) {
    if (!view->GetProperty(kShortcutRegistration))
      view->SetProperty(kShortcutRegistration, std::make_unique<CrescentShortcutRegistration>(browser));
    else view->GetProperty(kShortcutRegistration)->QueueUpdate();
  }
  if (browser->GetProfile()->IsOffTheRecord()) {
    if (view && !view->GetProperty(kPageFrameWatch))
      view->SetProperty(kPageFrameWatch, std::make_unique<CrescentPageFrameWatch>(browser));
    return;
  }
  // Phone sync starts with the browser when the person turned it on (a no-op otherwise, and after the first call).
  phone_sync::PhoneSync::Get()->StartIfEnabled();
  mac_sync::WhenSyncIsKnown(base::DoNothing());
  // Theme sync looks at its switch and the Hub from the first window on (crescent/theme_sync_browser.h).
  StartThemeSync();
  // Site icons travel with sync (crescent/site_icon_sync.h): a window of a Profile that has just opened is looked at again for pages whose icons the vault has.
  NoteWindowForSiteIconSync();
  // So do the looks of Profiles and Spaces (crescent/look_sync_browser.h).
  StartLookSync();
  // And the requests to archive a tab that is open on another computer (crescent/archive_elsewhere.h).
  StartArchiveElsewhere();
  // A move of a Space that was cut short by a quit or a crash is taken back (once, at the first window).
  static bool repaired = false;
  if (!repaired) {
    repaired = true;
    RepairInterruptedSpaceMoves();
  }
  // A phone signed in to the same Crescent account links itself to this browser while phone sync is on (crescent/cloud_account.h).
  if (auto* account = cloud::CloudAccount::ForProfile(browser->GetProfile())) account->StartLinking();
  // The Profile keeps a backup of the keychain record that startup chose and
  // put in Local State (crescent/keychain_namespace.h).
  if (auto* local_state = g_browser_process->local_state()) {
    const std::string& record = local_state->GetString(keychain::kRecordPref);
    auto* prefs = browser->GetProfile()->GetPrefs();
    if (!record.empty() && prefs->GetString(keychain::kRecordPref) != record)
      prefs->SetString(keychain::kRecordPref, record);
  }
#if BUILDFLAG(IS_MAC)
  // The Dock icon follows the Profile of the window being used.
  UpdateDockIcon(browser->GetProfile());
#endif
  if (view && !view->GetProperty(kAutoArchive))
    view->SetProperty(kAutoArchive, std::make_unique<CrescentAutoArchive>(browser));
  // Archived tabs are kept for 60 days, and a snapshot file nothing uses goes 30 days after nothing used it (issue #345): once
  // for the Profile, a while after its session has been restored, then each day (crescent/archive_views.cc).
  StartArchiveKeeping(browser->GetProfile());
}
}  // namespace crescent
