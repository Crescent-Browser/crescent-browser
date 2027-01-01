// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/record_page.h"
#include "crescent/subtle_scroll.h"
#include "crescent/content_blocking_site.h"
#include "crescent/command_bar.h"
#include "crescent/link_copy.h"
#include "crescent/keyboard_parity.h"
#include "crescent/last_tab_navigation.h"

#include "chrome/browser/ui/color/chrome_color_id.h"
#include "ui/gfx/color_utils.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "base/no_destructor.h"
#include "crescent/prism_views.h"
#include "crescent/themes.h"
#include "crescent/window_pins.h"
#include "crescent/appearance.h"
#include "crescent/onboarding.h"
#include "crescent/prism_mark.h"
#include "ui/gfx/geometry/skia_conversions.h"

#include <algorithm>
#include <array>
#include <map>
#include <numeric>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/feature_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ptr_exclusion.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/escape.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/task/single_thread_task_runner.h"
#include "base/path_service.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "cc/paint/paint_flags.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_provider_client.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_scheme_classifier.h"
#include "chrome/browser/autocomplete/shortcuts_backend_factory.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tab_ui_helper.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_delegate.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/contents_container_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/webui_url_constants.h"
#include "components/favicon/core/favicon_service.h"
#include "components/favicon_base/favicon_callback.h"
#include "components/sessions/core/session_id.h"
#include "components/favicon_base/favicon_types.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/omnibox/browser/autocomplete_controller.h"
#include "components/omnibox/browser/autocomplete_controller_config.h"
#include "components/omnibox/browser/autocomplete_enums.h"
#include "components/omnibox/browser/autocomplete_input.h"
#include "components/omnibox/browser/omnibox_pref_names.h"
#include "components/omnibox/browser/autocomplete_match.h"
#include "components/omnibox/browser/autocomplete_match_type.h"
#include "components/omnibox/browser/autocomplete_provider.h"
#include "components/omnibox/browser/autocomplete_result.h"
#include "components/omnibox/browser/shortcuts_backend.h"
#include "components/omnibox/common/omnibox_features.h"
#include "components/prefs/pref_service.h"
#include "components/search_engines/template_url.h"
#include "components/search_engines/template_url_service.h"
#include "components/search_engines/template_url_starter_pack_data.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "components/url_formatter/url_formatter.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "content/public/common/url_constants.h"
#include "crescent/command_bar_look.h"
#include "crescent/command_bar_placement.h"
#include "crescent/command_bar_rank.h"
#include "crescent/command_bar_selection.h"
#include "crescent/command_bar_scope.h"
#include "crescent/command_actions.h"
#include "crescent/command_file_entries.h"
#include "crescent/command_providers.h"
#include "crescent/command_registry.h"
#include "crescent/folder_registry.h"
#include "crescent/link_file_routes.h"
#include "crescent/menu_file_entries.h"
#include "crescent/mod_panels.h"
#include "crescent/notices.h"
#include "crescent/page_bar_policy.h"
#include "crescent/script_runner.h"
#include "crescent/settings_shortcut_catalog.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/sidebar_commands.h"
#include "crescent/split_layout.h"
#include "crescent/space_create_policy.h"
#include "crescent/space_menu.h"
#include "crescent/split_row_policy.h"
#include "chrome/browser/ui/tabs/split_tab_util.h"
#include "crescent/split_widths.h"
#include "crescent/start_pages_profile.h"
#include "crescent/start_page_policy.h"
#include "crescent/superboost_service.h"
#include "crescent/superboost_site.h"
#include "crescent/superboost_tabs.h"
#include "crescent/superboost_zap.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include <native/core/config/command_bar_words.h>
#include <native/core/config/links_map.h>
#include <native/core/config/places.h>
#include <native/core/config/program_rules.h>
#include "third_party/metrics_proto/omnibox_event.pb.h"
#include "third_party/metrics_proto/omnibox_focus_type.pb.h"
#include "third_party/metrics_proto/omnibox_input_type.pb.h"
#include "ui/accessibility/ax_action_data.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/base_window.h"
#include "ui/base/class_property.h"
#include "ui/base/l10n/time_format.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/color/color_provider_key.h"
#include "ui/display/display_observer.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/range/range.h"
#include "ui/gfx/render_text.h"
#include "ui/gfx/text_constants.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_targeter.h"
#include "ui/views/view_targeter_delegate.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/layout_types.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"
#include "url/url_constants.h"

namespace crescent {
namespace {

// Prism styling (design system v0.2, design/tokens.json, rounded since
// 2026-11-25): a rounded void panel and a soft rounded selection in the mode
// accent. Its edge, the fine outline and the hairline along its top, comes from
// the theme's tokens (crescent/command_bar_look.h).
struct CommandBarStyle {
  SkColor panel = prism::kPanel;
  SkColor separator = prism::kLine;                         // .09 white
  SkColor title = prism::kInk0;
  SkColor detail = prism::kInk2;  // ink-2 keeps AA contrast on the void panel
  SkColor hint = prism::kInk2;
  SkColor hint_selected = prism::kInk0;
  SkColor icon = prism::kInk1;
  SkAlpha selected_alpha = 0x40;  // accent 25%
  SkAlpha hover_alpha = 0x1A;
  int row_radius = 10;
  // The Start Page shares these field dimensions (start_page_policy.h).
  int width = kCommandBarWidth;
  int min_width = kCommandBarMinWidth;
  int edge = kCommandBarEdge;  // Minimum gap to the screen's work-area edges.
  int padding = kCommandBarPadding;
  int field_height = kCommandBarFieldHeight;
  int field_inset = 18;
  int field_font = 20;
  int row_inset = 12;
  int icon_size = 16;
  int title_font = 14;
  int detail_font = 12;
};
constexpr CommandBarStyle kStyle{};

// Colours and shape from the theme of the window's Space, or the Profile's in a
// window without one (CommandBarSpace). Every theme draws a rounded panel with
// the edge its tokens say; Prism has a translucent accent selection, the others
// a solid selected row. Set when a bar is created (one bar is open at a time)
// and again when the look changes under it (CommandBar::OnLookChanged).
struct CommandBarPalette {
  bool prism = true;
  bool dark = true;
  CommandBarLook look;  // the panel, its edge and the selected row's
  SkColor line = prism::kLine;
  SkColor title = prism::kInk0;
  SkColor detail = prism::kInk2;
  SkColor hint = prism::kInk2;
  SkColor hint_selected = prism::kInk0;
  SkColor icon = prism::kInk1;
  SkColor accent = prism::kSpectrumAccent;
  SkColor selected = prism::kSpectrumAccent;
  SkColor selected_text = prism::kInk0;
  bool operator==(const CommandBarPalette&) const = default;
};
CommandBarPalette& Palette() {
  static CommandBarPalette palette;
  return palette;
}

constexpr char16_t kPlaceholder[] = u"Search or Enter URL…";
constexpr char16_t kSwitchHint[] = u"Switch to Tab";
constexpr char16_t kOpenHint[] = u"Open";

enum class Mode {
  kNewTab,         // Cmd+T: Enter opens a new foreground tab.
  kCurrentURL,     // Cmd+L: prefilled; Enter navigates the active tab/pane.
  kSplitPane,      // Shift+Cmd+E: Enter navigates the new blank pane.
  kNeighbourPane,  // Shift+Cmd+E inside a split: Enter replaces the neighbour.
  kBlankWindow,    // Ctrl+Cmd+N, the Start Page: Enter navigates the target tab.
};

enum class RowKind { kMatch, kTab, kPin, kAction, kSpace, kFolder, kScope, kPendingSplit };

struct Row {
  RowKind kind = RowKind::kMatch;
  std::u16string title;
  std::u16string detail;
  std::u16string hint;
  ui::ImageModel icon;
  GURL favicon_url;  // Looked up asynchronously for autocomplete rows.
  AutocompleteMatch match;
  base::WeakPtr<tabs::TabInterface> tab;
  int command = 0;
  bool left = false;
  std::string space_id;   // kSpace, kFolder
  std::string folder_id;  // kFolder; kPendingSplit: the saved split view's id in the import
  std::u16string keyword; // kScope: the scope it enters
  std::string menu_node;   // kAction: the row of menus.toml it is, by its id; asked about again when it runs (MenuFileEntries::MayRun)
  std::string menu_group;  // kScope: the group of menus.toml it enters (crescent/menu_file_entries.h), instead of a keyword scope
  std::string user_id;       // kAction from commands.jsonc: the entry's id
  std::u16string user_text;  // ... and, for a template, the text typed after its alias
  bool runnable = true;      // ... false: Return does nothing (a template with no text yet)
  bool leads = false;        // a provider's row, or the row that says why it cannot run: it leads the list (CommandBarMergeOrderLed)
  // A row of a provider's list (kProviderRowAction): `user_id` is its entry, `user_text` the query its program was asked, and these the row's own two fields.
  std::string provider_value;
  std::string provider_label;
  // A split view is one result (crescent/split_row_policy.h): each page's icon and title, side by side; `title` joins the titles.
  std::vector<ui::ImageModel> split_icons;
  std::vector<std::u16string> split_titles;
  std::vector<GURL> split_favicon_urls;  // kPendingSplit: each page's address, looked up asynchronously for its own icon (the generic one stands until it arrives)
  std::string identity;  // what the row is and what Return does with it, when the rows were made (CommandBar::IdentityOf)
};

struct ActionSpec {
  int command;
  std::u16string_view name;
  std::array<std::u16string_view, 3> aliases;  // native/core/config/command_bar_words.h
  // Points at a generated static icon; this table is a static constant.
  RAW_PTR_EXCLUSION const gfx::VectorIcon* icon;
  bool left;
  bool featured;  // Offered with empty input.
};

// Not browser commands: open chrome://crescent-welcome and Getting Started
// (handled here).
constexpr int kWelcomeAction = -2150;
constexpr int kGuideAction = -2151;
// An entry of the person's commands.jsonc (crescent/command_file_entries.h): opens a page; the row names the entry.
constexpr int kUserCommandAction = -2152;
// The one line of a menu group that holds nothing here: Return on it does nothing.
constexpr int kMenuNoteAction = -2153;
// A row a provider's program printed, or what stands for it while there is none ("searching…", "no answer"): crescent/command_providers.h.
constexpr int kProviderRowAction = -2154;
// The command of a mod's panel or page (mod_panels.h): `user_id` is its id.
constexpr int kModPanelAction = -2155;
// A command of a boost whose script runs on the page in front (crescent/superboost_script_policy.h); `user_id` is its id.
constexpr int kBoostCommandAction = -2156;
// Modes (modes/<name>.toml): the registry's mode.off and mode.show, and the row of one mode, whose `user_id` is its id.
constexpr int kModeOffAction = -2157;
constexpr int kModeShowAction = -2158;
constexpr int kModeRowAction = -2159;

// Windows has no File menu to hold the last five (sidebar_commands.h, kAppMenuNewCommands), so the bar lists them too.
constexpr size_t kActionCount = BUILDFLAG(IS_WIN) ? 22 : 17;

const std::array<ActionSpec, kActionCount>& Actions() {
  static const std::array<ActionSpec, kActionCount> actions{{
      {kSplitRightCommandBarCommand, u"Add Right Split",
       config::CommandBarWordsOf("split.add_right"), &kSplitSceneRightIcon, false, true},
      {kSplitRightCommandBarCommand, u"Add Left Split",
       config::CommandBarWordsOf("split.add_left"), &kSplitSceneLeftIcon, true, false},
      {kCreateSpaceCommand, u"Create Space", config::CommandBarWordsOf("space.create"),
       &kAddIcon, false, false},
      {kClearTodayCommand, u"Clear Today", config::CommandBarWordsOf("today.clear"),
       &kDeleteIcon, false, false},
      {kCopyCleanURLCommand, u"Copy URL", config::CommandBarWordsOf("url.copy_clean"),
       &vector_icons::kContentCopyIcon, false, true},
      {kToggleSidebarCommand, u"Toggle Sidebar",
       config::CommandBarWordsOf("sidebar.toggle"), &kDockToLeftIcon, false, false},
      // Snapshots (crescent/snapshot_capture.h); Open Live Page only on a snapshot tab.
      // Blocking ads, trackers and cookie banners on this page's site (crescent/content_blocking_site.h); the row's title names what it will do.
      {kToggleSiteBlockingCommand, u"Blocking on This Site", config::CommandBarWordsOf("site.toggle_blocking"),
       &vector_icons::kShieldIcon, false, false},
      // The page's SuperBoost (crescent/superboost_site.h); the row's title names what it will do.
      {kToggleSuperBoostCommand, u"SuperBoost on This Site", config::CommandBarWordsOf("superboost.toggle_site"),
       &kBoltIcon, false, false},
      // Hide a part of the page for good (crescent/superboost_zap.h); the row's title is "Stop Zapping" while picking.
      {kZapSuperBoostCommand, u"Zap an Element", config::CommandBarWordsOf("superboost.zap"),
       &kBoltIcon, false, false},
      // Films the window's pages (crescent/record_page.h); the row's title is "Stop Recording" while something is recorded.
      {kRecordPageCommand, u"Record Page", config::CommandBarWordsOf("capture.record_page"),
       &vector_icons::kVideocamIcon, false, false},
      {kTakeSnapshotCommand, u"Take Snapshot", config::CommandBarWordsOf("snapshot.take"),
       &kScreenshotRegionIcon, false, false},
      {kOpenLivePageCommand, u"Open Live Page", config::CommandBarWordsOf("snapshot.open_live_page"),
       &kOpenInNewIcon, false, true},
      {IDC_OPTIONS, u"Settings", config::CommandBarWordsOf("settings.open"),
       &vector_icons::kSettingsIcon, false, false},
      {kWelcomeAction, u"Welcome to Crescent Browser", config::CommandBarWordsOf("welcome.open"),
       &vector_icons::kCelebrationIcon, false, false},
      {kGuideAction, u"Getting Started", config::CommandBarWordsOf("guide.open"),
       &vector_icons::kLightbulbIcon, false, false},
      {kModeOffAction, u"Turn Mode Off", config::CommandBarWordsOf("mode.off"),
       &vector_icons::kSettingsIcon, false, false},
      {kModeShowAction, u"Show Modes", config::CommandBarWordsOf("mode.show"),
       &vector_icons::kSettingsIcon, false, false},
#if BUILDFLAG(IS_WIN)
      {kBlankWindowCommand, u"Blank Window", {u"new blank window", u"empty window", u""},
       &kOpenInNewIcon, false, false},
      {kNewLittleCrescentWindowCommand, u"New Little Crescent Window",
       {u"little crescent", u"little window", u"quick window"}, &kOpenInNewIcon, false, false},
      {kNewDocumentCommand, u"New Document", {u"document", u"doc", u""}, &kAddIcon, false, false},
      {kCopyFullPageCaptureCommand, u"Capture Full Page", {u"full page", u"full-page capture", u"screenshot"},
       &kScreenshotRegionIcon, false, false},
      {kCapturePortraitCommand, u"Capture in Portrait Mode", {u"portrait", u"screenshot", u""},
       &kScreenshotRegionIcon, false, false},
#endif
  }};
  return actions;
}

// The stable id a built-in action row has in the command registry (crescent/command_registry.h): the name menus.toml gives it. Empty when it has none.
std::string_view ActionId(const ActionSpec& spec) {
  if (spec.left) return "split.add_left";
  if (spec.command == kWelcomeAction) return "welcome.open";
  if (spec.command == kGuideAction) return "guide.open";
  if (spec.command == kModeOffAction) return "mode.off";
  if (spec.command == kModeShowAction) return "mode.show";
  return CommandStringId(spec.command).value_or(std::string_view());
}

// A Guest window is someone else's use of this computer: it switches no mode.
constexpr char kNoGuestModes[] = "modes cannot be switched in a Guest window";
bool GuestWindow(BrowserWindowInterface* browser) { return browser->GetProfile()->IsGuestSession(); }

// Turns the mode `id` on, or with "off" turns the one that is on off. Empty when that is how things are now, else why not.
std::string SwitchMode(const std::string& id) {
  ConfigService* service = ConfigService::Get();
  if (!service) return "modes are not ready yet";
  switch (service->SwitchMode(id)) {
    case ConfigService::ModeSwitch::kSwitched:
      return std::string();
    case ConfigService::ModeSwitch::kSafeMode:
      return "modes are off in safe mode";
    case ConfigService::ModeSwitch::kDoesNotRead:
      return base::StrCat({config::ModeFileName(id), " does not read"});
    case ConfigService::ModeSwitch::kMissing:
      return base::StrCat({"there is no mode ", id});
  }
}

// What the bar's mode rows show: which mode is on, and each mode's title.
std::string ModesShown(const ConfigService& service) {
  std::string shown = service.active_mode_id();
  for (const config::Mode& mode : service.modes()) base::StrAppend(&shown, {"\n", mode.id, "=", mode.title});
  return shown;
}

// What running a command or action of the registry takes: the number the bar runs (an action has none: the bar's own numbers stand for it), which side a split opens
// on, and the command's own name. None for an id the registry does not have.
struct RegisteredTarget {
  int command = 0;
  bool left = false;
  std::u16string_view label;
};
std::optional<RegisteredTarget> RegisteredTargetOf(std::string_view id) {
  for (const RegisteredCommand& registered : kRegisteredCommands) {
    if (registered.id != id) continue;
    RegisteredTarget target;
    target.label = registered.label;
    if (id == "split.add_left") {
      target.command = kSplitRightCommandBarCommand;
      target.left = true;
    } else if (id == "welcome.open") {
      target.command = kWelcomeAction;
    } else if (id == "guide.open") {
      target.command = kGuideAction;
    } else if (id == "mode.off") {
      target.command = kModeOffAction;
    } else if (id == "mode.show") {
      target.command = kModeShowAction;
    } else if (registered.number != 0) {
      target.command = registered.number;
    } else {
      return std::nullopt;
    }
    return target;
  }
  return std::nullopt;
}

constexpr config::Os ThisOs() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

// The places a path and a program of commands.jsonc are filled with (config::CommandContext): this computer's folders, the config folder, and the names local/paths.toml
// gives. Read when it is asked, so a folder moved in Settings, or a name added to local/paths.toml, counts at once.
config::CommandContext CommandPlaces(BrowserWindowInterface* browser) {
  config::CommandContext places;
  places.windows = ThisOs() == config::Os::kWindows;
  const auto folder_text = [](int key) {
    base::FilePath folder;
    return base::PathService::Get(key, &folder) ? folder.AsUTF8Unsafe() : std::string();
  };
  places.home = CommandHomeFolder();  // HOME, as the runner takes it: `~/` is one folder for what is checked and what is started
  places.documents = folder_text(chrome::DIR_USER_DOCUMENTS);
  places.desktop = folder_text(base::DIR_USER_DESKTOP);
  // The Profile's own download folder (Settings > Downloads), not the system's.
  places.downloads = folder_text(chrome::DIR_DEFAULT_DOWNLOADS);
  if (browser) {
    if (auto* downloads = DownloadPrefs::FromBrowserContext(browser->GetProfile())) {
      const base::FilePath chosen = downloads->DownloadPath();
      if (!chosen.empty()) places.downloads = chosen.AsUTF8Unsafe();
    }
  }
  if (ConfigService* service = ConfigService::Get()) {
    places.config_folder = service->config_folder().AsUTF8Unsafe();
    if (const config::Value* merged = service->merged(config::kPathsFileName)) places.paths = config::ResolvePaths(*merged, ThisOs()).paths;
  }
  return places;
}

// What running the entry `id` would do in `browser` now (BarEntryRuns); empty when there is no such entry.
std::string EntryRunsNow(BrowserWindowInterface* browser, const std::string& id) {
  const CommandFileEntries& files = CommandFileEntries::Get();
  const config::CommandEntry* entry = files.Find(id);
  return entry ? BarEntryRuns(*entry, files.entries(), CommandPlaces(browser)) : std::string();
}

// The key keybindings.toml gives an entry of commands.jsonc, as the bar shows it beside the row; empty when no line binds it.
std::u16string EntryKeyText(const std::string& id) {
  const FileKeymap& keymap = ActiveFileKeymap();
  for (const auto& target : keymap.targets) {
    if (target.second != id) continue;
    for (const auto& key : keymap.keys) {
      if (key.second.command == target.first) return key.first.GetShortcutText();
    }
  }
  return std::u16string();
}

// What the bar asks of the matching in this window (command_file_entries.h): a private or guest window does not offer an entry that hands the page's text on, and an entry
// that cannot run now says why. The words are made when the row is made, from the switch, the platform and the places as they are then.
CommandMatchOptions EntryMatchOptions(BrowserWindowInterface* browser) {
  CommandMatchOptions options;
  options.off_the_record = browser->GetProfile()->IsOffTheRecord();
  const std::string refusal = config::ProgramStartRefusal(ThisOs(), ScriptRunner::Get().allowed());
  options.wait_text = [refusal, places = CommandPlaces(browser)](const config::CommandEntry& entry) {
    return CommandEntryWaitText(entry, CommandFileEntries::Get().entries(), refusal, places);
  };
  return options;
}

// What the row of an entry says it is: a page of its own kind opens like a typed page ("Action", as always); the others are commands.
std::u16string EntryDetail(const config::CommandEntry* entry) {
  return entry && entry->kind != config::CommandKind::kUrl ? u"Command" : u"Action";
}

bool IsNormalWindow(BrowserWindowInterface* browser) {
  return browser &&
         browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL &&
         browser->GetTabStripModel() &&
         !browser->GetTabStripModel()->closing_all() &&
         BrowserView::GetBrowserViewForBrowser(browser);
}

bool IsInWindow(BrowserWindowInterface* browser, const tabs::TabInterface* tab) {
  return browser && tab && tab->GetBrowserWindowInterface() == browser &&
         browser->GetTabStripModel()->GetIndexOfTab(tab) != TabStripModel::kNoTab;
}

// Stashed pins can be discarded or unloaded: their identity is the saved URL.
GURL PageURL(tabs::TabInterface* tab) {
  auto* contents = tab->GetContents();
  if (tab->IsPinned()) {
    const GURL saved = SavedURL(contents);
    if (saved.is_valid() && (IsStashed(contents) || IsPinUnloaded(tab)))
      return saved;
  }
  GURL url = contents->GetLastCommittedURL();
  if (url.is_empty()) url = contents->GetVisibleURL();
  if (url.is_empty() && tab->IsPinned()) url = SavedURL(contents);
  return url;
}

// The address the bar starts with for the page: the one the page bar shows (a page that is loading shows its new address), and an unloaded pin's saved one.
GURL ShownPageURL(tabs::TabInterface* tab) {
  auto* contents = tab->GetContents();
  if (tab->IsPinned() && (IsStashed(contents) || IsPinUnloaded(tab))) return PageURL(tab);
  GURL url = ShownAddress(contents->GetVisibleURL(), contents->GetLastCommittedURL());
  if (url.is_empty() && tab->IsPinned()) url = SavedURL(contents);
  return url;
}

bool SameURL(const GURL& a, const GURL& b) {
  return a.is_valid() && b.is_valid() && a.GetWithoutRef() == b.GetWithoutRef();
}

bool IsNewTabLike(const GURL& url) {
  return url.is_empty() || url.IsAboutBlank() || IsNewTabPageURL(url);
}

}  // namespace

bool IsSpaceFiller(const tabs::TabInterface* tab) {
  if (!tab || tab->IsPinned() || tab->IsSplit()) return false;
  auto* contents = tab->GetContents();
  if (!contents) return false;
  auto& controller = contents->GetController();
  if (controller.GetEntryCount() > 1) return false;
  // A page on its way in (Enter in the bar, a link on the Start Page) makes it a tab of its own. A page of the person's or a mod's that a new tab shows, with the mark
  // (start_slot.h), is still the new tab's own.
  if (const auto* pending = controller.GetPendingEntry()) {
    if (!IsNewTabPageURL(pending->GetURL()) && !IsScheduledNewTab(contents, pending)) return false;
    // A second Close Tab can arrive before the last-tab blank commits.
    if (controller.IsInitialBlankNavigation() && IsBlankStartPageURL(pending->GetURL())) return true;
  }
  // The page's own address: the tab's (virtual) one reads chrome://newtab for an extension's or a policy's
  // new tab page too, which is a page of its own, not an empty state.
  if (const GURL& page = contents->GetPrimaryMainFrame()->GetLastCommittedURL(); !page.is_empty()) {
    return IsNewTabPageURL(page) || IsScheduledNewTab(contents, controller.GetLastCommittedEntry());
  }
  // Not committed yet (a new tab's first page on its way in): what it is about to show.
  return IsNewTabPageURL(contents->GetVisibleURL());
}

namespace {

// An untouched new-tab page is not worth a "Switch to Tab" suggestion.
bool IsUntouchedNewTab(tabs::TabInterface* tab) {
  auto& controller = tab->GetContents()->GetController();
  const auto* pending = controller.GetPendingEntry();
  auto* contents = tab->GetContents();
  return !tab->IsPinned() && controller.GetEntryCount() <= 1 &&
         !(pending && !IsNewTabLike(pending->GetURL()) && !IsScheduledNewTab(contents, pending)) &&
         (IsNewTabLike(PageURL(tab)) || IsScheduledNewTab(contents, controller.GetLastCommittedEntry()));
}

const base::ListValue* SpaceRecords(BrowserWindowInterface* browser) {
  if (!CanUseSpaces(browser)) return nullptr;
  return browser->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces");
}

const base::DictValue* SpaceRecord(BrowserWindowInterface* browser, std::string_view id) {
  if (const auto* spaces = SpaceRecords(browser)) {
    for (const auto& value : *spaces) {
      const auto* record = value.GetIfDict();
      const auto* record_id = record ? record->FindString("id") : nullptr;
      if (record_id && *record_id == id) return record;
    }
  }
  return nullptr;
}

// Space names are shown only when this Profile has more than one Space.
std::u16string SpaceLabel(BrowserWindowInterface* browser, const tabs::TabInterface* tab) {
  const auto* spaces = SpaceRecords(browser);
  if (!spaces || spaces->size() < 2) return {};
  const auto* record = SpaceRecord(browser, SpaceForTab(browser, tab));
  const auto* name = record ? record->FindString("name") : nullptr;
  return name ? base::UTF8ToUTF16(*name) : std::u16string();
}

// A Space may carry an "accent" ("#RRGGBB"); the registry has none today, so
// Spectrum falls back to #8B6CFF. Mono always uses titanium #C4CCD8.
std::optional<SkColor> SpaceAccentColor(BrowserWindowInterface* browser) {
  if (const auto* record = SpaceRecord(browser, ActiveSpace(browser))) {
    for (const char* key : {"accent", "color"}) {
      const auto* hex = record->FindString(key);
      uint32_t rgb = 0;
      if (hex && hex->size() == 7 && (*hex)[0] == '#' &&
          base::HexStringToUInt(std::string_view(*hex).substr(1), &rgb)) {
        return SkColorSetA(static_cast<SkColor>(rgb), 0xFF);
      }
    }
  }
  return std::nullopt;
}

AppearanceMode ModeFor(BrowserWindowInterface* browser) {
  return ReadAppearanceMode(browser ? browser->GetProfile()->GetPrefs() : nullptr);
}

SkColor SpaceAccent(BrowserWindowInterface* browser) {
  return AppearanceAccent(ModeFor(browser), SpaceAccentColor(browser));
}

// The Space whose look the window's bar shows, empty for the Profile's own (crescent/command_bar_look.h).
std::string LookSpace(BrowserWindowInterface* browser) {
  if (!browser) return std::string();
  Profile* profile = browser->GetProfile();
  return CommandBarSpace(CanUseSpaces(browser), profile->IsOffTheRecord() || profile->IsGuestSession(), ActiveSpace(browser));
}

CommandBarPalette MakePalette(BrowserWindowInterface* browser) {
  CommandBarPalette p;
  if (!browser) return p;
  Profile* profile = browser->GetProfile();
  // For no Space this is the Profile's stored theme. CurrentThemeTokens would be the Space that a normal window of the Profile shows, and its preview.
  const ThemeTokens t = SpaceThemeTokens(profile, LookSpace(browser));
  p.prism = t.theme == Theme::kPrism;
  p.dark = themecolor::Luminance(t.panel) < 0.35;
  p.line = p.prism ? SkColor(prism::kLine) : SkColor(t.panel_line);
  p.title = SkColor(t.panel_text);
  p.detail = SkColor(t.panel_dim);
  p.hint = SkColor(t.panel_dim);
  p.hint_selected = SkColor(t.panel_selected_text);
  p.icon = p.prism ? SkColor(prism::kInk1) : SkColor(t.panel_dim);
  // Prism's Spectrum follows the active Space's accent.
  p.accent = p.prism ? SpaceAccent(browser) : SkColor(t.accent);
  p.look = CommandBarLookFor(t, ModeFor(browser));
  p.selected = SkColor(t.panel_selected);
  p.selected_text = SkColor(t.panel_selected_text);
  return p;
}

std::u16string Joined(std::u16string a, std::u16string_view b) {
  if (a.empty()) return std::u16string(b);
  if (!b.empty()) a += u" · " + std::u16string(b);
  return a;
}

std::u16string Ago(base::Time time) {
  const base::TimeDelta delta = base::Time::Now() - time;
  if (time.is_null() || delta < base::Minutes(1)) return u"Just now";
  return ui::TimeFormat::Simple(ui::TimeFormat::FORMAT_ELAPSED,
                                ui::TimeFormat::LENGTH_LONG, delta);
}

std::u16string DisplayURL(const GURL& url) {
  // Without a user name or password, as Chromium's own address bar omits them (crescent/url_display.h).
  // An invalid address has no text (FormatUrl would show it as written, sign-in and all).
  const GURL shown = WithoutUserInfo(url);
  if (!shown.is_valid()) return std::u16string();
  return url_formatter::FormatUrl(shown, url_formatter::kFormatUrlOmitNothing,
                                  base::UnescapeRule::SPACES, nullptr, nullptr,
                                  nullptr);
}

std::u16string HostLabel(const GURL& url) {
  std::string host(url.host());
  if (host.starts_with("www.")) host = host.substr(4);
  return host.empty() ? DisplayURL(url) : base::UTF8ToUTF16(host);
}

// The effective binding, including Settings remaps and keybindings.toml, as shown in Settings.
std::u16string ShortcutText(BrowserWindowInterface* browser, int command, bool left) {
  if (left) return {};
  ui::Accelerator accelerator;
  if (const auto chosen = ChosenShortcut(g_browser_process->local_state(), command)) {
    return *chosen ? (*chosen)->GetShortcutText() : std::u16string();
  }
#if BUILDFLAG(IS_MAC)
  if (GetMacSettingsShortcut(command, &accelerator)) return accelerator.GetShortcutText();
  // Hidden-table shortcut (global_keyboard_shortcuts_mac.mm): the registry's first key.
  if (command == kSplitRightCommandBarCommand) {
    if (const auto keys = DefaultKeysFor(command); !keys.empty()) return keys.front().GetShortcutText();
  }
#endif
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (view && view->GetAccelerator(command, &accelerator)) return accelerator.GetShortcutText();
  return {};
}

gfx::FontList Font(int size, gfx::Font::Weight weight = gfx::Font::Weight::NORMAL) {
  const gfx::FontList base;
  return base.DeriveWithSizeDelta(size - base.GetFontSize()).DeriveWithWeight(weight);
}

ui::ImageModel Icon(const gfx::VectorIcon& icon) {
  return ui::ImageModel::FromVectorIcon(icon, Palette().icon, kStyle.icon_size);
}

// The bar's row for one row of a provider. Its detail shows the address when the value is one, then what the program says about the row.
Row ProviderResultRow(const ProviderBarRow& found, const std::string& entry_id) {
  Row row;
  row.kind = RowKind::kAction;
  row.command = kProviderRowAction;
  row.title = found.title;
  row.detail = Joined(found.address.is_valid() ? DisplayURL(found.address) : std::u16string(), found.subtitle);
  if (row.detail.empty()) row.detail = u"Command";
  row.icon = Icon(found.address.is_valid() ? kOpenInNewIcon : vector_icons::kSearchIcon);
  row.user_id = entry_id;
  row.user_text = base::UTF8ToUTF16(found.choice.query);
  row.provider_value = found.choice.value;
  row.provider_label = found.choice.label;
  row.runnable = found.runnable;
  row.leads = true;
  return row;
}

ui::ImageModel TabIcon(tabs::TabInterface* tab) {
  if (auto* helper = TabUIHelper::From(tab)) {
    auto favicon = helper->GetFavicon();
    if (!favicon.IsEmpty()) return favicon;
  }
  return Icon(tab->IsPinned() ? kKeepIcon : kTabIcon);
}

std::u16string TabTitle(tabs::TabInterface* tab) {
  if (auto name = PinName(tab->GetContents()); !name.empty()) return name;
  if (auto* helper = TabUIHelper::From(tab)) {
    auto title = helper->GetTitle();
    if (!title.empty()) return title;
  }
  return DisplayURL(PageURL(tab));
}

// The pages of the split view `tab` is a page of, in order; just `tab` when it is in none.
std::vector<tabs::TabInterface*> SplitPages(tabs::TabInterface* tab) {
  auto* window = tab->GetBrowserWindowInterface();
  const auto split = tab->GetSplit();
  if (!window || !split || !window->GetTabStripModel()->ContainsSplit(*split)) return {tab};
  return window->GetTabStripModel()->GetSplitData(*split)->ListTabs();
}

// What a split view's one result stands for: the page it showed last, as a press on its row in the sidebar opens it. A tab in no split
// view stands for itself.
tabs::TabInterface* SplitRepresentative(tabs::TabInterface* tab) {
  auto* window = tab->GetBrowserWindowInterface();
  const auto split = tab->GetSplit();
  if (!window || !split || !window->GetTabStripModel()->ContainsSplit(*split)) return tab;
  auto* model = window->GetTabStripModel();
  const int index = split_tabs::GetIndexOfLastActiveTab(model, *split);
  return index >= 0 && index < model->count() ? model->GetTabAtIndex(index) : tab;
}

// `list` with each split view's pages as its one representative, the others dropped (order kept).
void CollapseSplitPages(std::vector<tabs::TabInterface*>* list) {
  std::vector<tabs::TabInterface*> out;
  for (auto* tab : *list) {
    auto* representative = SplitRepresentative(tab);
    if (std::ranges::find(out, representative) == out.end()) out.push_back(representative);
  }
  *list = std::move(out);
}

// Excluded: AI/"ask" engines, page-scoped search, and match types this bar
// cannot present or open.
bool IsPresentable(const AutocompleteMatch& match, TemplateURLService* service) {
  using Type = AutocompleteMatch::Type;
  switch (match.type) {
    case Type::kNullResultMessage:
    case Type::kPedal:
    case Type::kHistoryEmbeddings:
    case Type::kHistoryEmbeddingsAnswer:
    case Type::kHistoryCluster:
    case Type::kDocumentSuggestion:
    case Type::kFeaturedEnterpriseSearch:
    case Type::kTileSuggestion:
    case Type::kTileNavsuggest:
    case Type::kTileMostVisitedSite:
    case Type::kTileRepeatableQuery:
    case Type::kTabGroup:
    case Type::kCrossDeviceTab:
    case Type::kClipboardUrl:
    case Type::kClipboardText:
    case Type::kClipboardImage:
    case Type::kVoiceSuggest:
      return false;
    default:
      break;
  }
  // "@tabs Search tabs": only the scopes the bar offers (no AI ones).
  if (match.type == Type::kStarterPack) {
    const auto* turl = service ? match.GetTemplateURL(service) : nullptr;
    using Id = template_url_starter_pack_data::StarterPackId;
    return turl && (turl->starter_pack_id() == Id::kBookmarks || turl->starter_pack_id() == Id::kHistory ||
                    turl->starter_pack_id() == Id::kTabs);
  }
  if (!match.destination_url.is_valid()) return false;
  if (const auto* turl = service ? match.GetTemplateURL(service) : nullptr) {
    if (turl->is_ask_type() ||
        turl->starter_pack_id() == template_url_starter_pack_data::StarterPackId::kPage)
      return false;
  }
  return true;
}

class CommandBar;

// ---------------------------------------------------------------------------
// Views.

class CommandBarField : public views::Textfield {
  METADATA_HEADER(CommandBarField, views::Textfield)

 public:
  explicit CommandBarField(base::RepeatingClosure value_set)
      : value_set_(std::move(value_set)) {}
  // Assistive technology can set the value; refresh suggestions as typing
  // would (Textfield::SetText does not notify its controller).
  bool HandleAccessibleAction(const ui::AXActionData& action_data) override {
    const bool edit = action_data.action == ax::mojom::Action::kSetValue ||
                      action_data.action == ax::mojom::Action::kReplaceSelectedText;
    const bool handled = views::Textfield::HandleAccessibleAction(action_data);
    if (edit && handled) value_set_.Run();
    return handled;
  }
  // Keep bar navigation keys away from focus traversal and dialog accelerators.
  bool SkipDefaultKeyEventProcessing(const ui::KeyEvent& event) override {
    switch (event.key_code()) {
      case ui::VKEY_TAB:
      case ui::VKEY_ESCAPE:
      case ui::VKEY_RETURN:
      case ui::VKEY_UP:
      case ui::VKEY_DOWN:
        return true;
      default:
        return views::Textfield::SkipDefaultKeyEventProcessing(event);
    }
  }
  // The bar's own colours, as its rows have, not the omnibox colours of the Profile's window. A Textfield takes its text's colour as a colour id, which it reads again
  // with each change of theme, and the placeholder's too, so the placeholder is painted here.
  void ShowColours() {
    SetColor(Palette().title);
    SchedulePaint();
  }
  void ShowPlaceholder(const std::u16string& text) {
    placeholder_ = text;
    GetViewAccessibility().SetPlaceholder(base::UTF16ToUTF8(text));
    SchedulePaint();
  }
  void OnThemeChanged() override {
    views::Textfield::OnThemeChanged();
    ShowColours();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    views::Textfield::OnPaint(canvas);
    if (!GetText().empty()) return;
    canvas->DrawStringRectWithFlags(placeholder_, GetFontList(), Palette().hint, GetRenderText()->display_rect(),
                                    placeholder_text_draw_flags() | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }

 private:
  base::RepeatingClosure value_set_;
  std::u16string placeholder_;
};
BEGIN_METADATA(CommandBarField)
END_METADATA

class CommandBarRowView : public views::View, public views::ViewTargeterDelegate {
  METADATA_HEADER(CommandBarRowView, views::View)

 public:
  using Callback = base::RepeatingCallback<void(CommandBarRowView*)>;
  using HoverCallback = base::RepeatingCallback<void(CommandBarRowView*, const gfx::Point&)>;  // with the pointer's place on the screen
  CommandBarRowView(const Row& row, HoverCallback hover, Callback activate)
      : hover_(std::move(hover)), activate_(std::move(activate)) {
    SetEventTargeter(std::make_unique<views::ViewTargeter>(this));
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal,
        gfx::Insets::VH(0, kStyle.row_inset), kStyle.row_inset));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    if (row.split_icons.empty()) {
      icon_ = AddChildView(std::make_unique<views::ImageView>());
      icon_->SetImageSize(gfx::Size(kStyle.icon_size, kStyle.icon_size));
      icon_->SetImage(row.icon);
      icon_->GetViewAccessibility().SetIsIgnored(true);
    } else {
      // A split view: each page's icon, side by side.
      auto* icons = AddChildView(std::make_unique<views::View>());
      icons->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 3))
          ->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
      icons->GetViewAccessibility().SetIsIgnored(true);
      for (const ui::ImageModel& image : row.split_icons) {
        auto* page_icon = icons->AddChildView(std::make_unique<views::ImageView>());
        page_icon->SetImageSize(gfx::Size(kStyle.icon_size, kStyle.icon_size));
        page_icon->SetImage(image);
        page_icon->GetViewAccessibility().SetIsIgnored(true);
        split_icon_views_.push_back(page_icon);
      }
    }
    auto* text = AddChildView(std::make_unique<views::View>());
    text->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), 1));
    layout->SetFlexForView(text, 1);
    if (row.split_titles.empty()) {
      title_ = AddLabel(text, row.title, kStyle.title_font, gfx::Font::Weight::MEDIUM, Palette().title);
      title_labels_.push_back(title_);
    } else {
      // The pages' titles side by side, as Arc writes them: "Coiled | Compute Engine": the first title, a thin bar, the second, each as wide as
      // its text and elided only when the row is too narrow for both (then each gives up room in proportion to its length).
      auto* titles = text->AddChildView(std::make_unique<views::View>());
      auto* title_layout = titles->SetLayoutManager(std::make_unique<views::FlexLayout>());
      title_layout->SetOrientation(views::LayoutOrientation::kHorizontal).SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
      titles->GetViewAccessibility().SetIsIgnored(true);
      for (size_t i = 0; i < row.split_titles.size(); ++i) {
        if (i > 0) {
          auto* divider = titles->AddChildView(std::make_unique<views::View>());
          divider->SetPreferredSize(gfx::Size(1, kStyle.title_font));
          divider->SetBackground(views::CreateSolidBackground(SkColorSetA(Palette().detail, 0xA0)));
          divider->SetProperty(views::kMarginsKey, gfx::Insets::VH(0, 7));
          divider->GetViewAccessibility().SetIsIgnored(true);
        }
        auto* label = AddLabel(titles, row.split_titles[i], kStyle.title_font, gfx::Font::Weight::MEDIUM, Palette().title);
        label->SetProperty(views::kFlexBehaviorKey,
                           views::FlexSpecification(views::MinimumFlexSizeRule::kScaleToZero, views::MaximumFlexSizeRule::kPreferred)
                               .WithWeight(std::max<int>(1, static_cast<int>(row.split_titles[i].size()))));
        title_labels_.push_back(label);
      }
      title_ = title_labels_.front();
    }
    if (!row.detail.empty())
      detail_ = AddLabel(text, row.detail, kStyle.detail_font, gfx::Font::Weight::NORMAL, Palette().detail);
    if (!row.hint.empty()) {
      hint_ = AddLabel(this, row.hint, kStyle.detail_font, gfx::Font::Weight::NORMAL, Palette().hint);
      hint_->SetHorizontalAlignment(gfx::ALIGN_RIGHT);
    }
    SetPreferredSize(gfx::Size(kStyle.width, kCommandBarRowHeight));
    GetViewAccessibility().SetRole(ax::mojom::Role::kListBoxOption);
    GetViewAccessibility().SetDefaultActionVerb(ax::mojom::DefaultActionVerb::kSelect);
    GetViewAccessibility().SetName(row.title);
    GetViewAccessibility().SetDescription(Joined(row.detail, row.hint));
    GetViewAccessibility().SetIsSelected(false);
  }

  // Replaces the hint, for example "Open in Background" while Cmd is held.
  void SetHint(const std::u16string& hint, const std::u16string& detail) {
    if (!hint_) return;
    hint_->SetText(hint);
    GetViewAccessibility().SetDescription(Joined(detail, hint));
  }

  void SetSelected(bool selected) {
    if (selected_ == selected) return;
    selected_ = selected;
    GetViewAccessibility().SetIsSelected(selected);
    const CommandBarPalette& p = Palette();
    if (hint_) hint_->SetEnabledColor(selected ? p.hint_selected : p.hint);
    // Solid selections (not Prism's translucent facets) recolour the text.
    if (!p.prism) {
      for (auto& label : title_labels_) label->SetEnabledColor(selected ? p.selected_text : p.title);
      if (detail_) detail_->SetEnabledColor(selected ? color_utils::AlphaBlend(p.selected_text, p.selected, 0.72f) : p.detail);
    }
    SchedulePaint();
  }
  bool selected() const { return selected_; }
  void SetIcon(const ui::ImageModel& icon) {
    if (icon_) icon_->SetImage(icon);  // (a split view's result has its pages' own icons)
  }
  void SetSplitIcon(size_t pane, const ui::ImageModel& icon) {
    if (pane < split_icon_views_.size()) split_icon_views_[pane]->SetImage(icon);
  }

  // Assistive technology "press"/default action runs the option.
  bool HandleAccessibleAction(const ui::AXActionData& action_data) override {
    if (action_data.action != ax::mojom::Action::kDoDefault)
      return views::View::HandleAccessibleAction(action_data);
    activate_.Run(this);
    return true;
  }

  // views::ViewTargeterDelegate: the pointer's events over the icon and the texts are the row's, as nothing in a row can be pressed by itself. (The texts keep their
  // tooltips, which SetCanProcessEventsWithinSubtree would take away.)
  views::View* TargetForRect(views::View* root, const gfx::Rect& rect) override { return root; }

  // views::View:
  void OnPaintBackground(gfx::Canvas* canvas) override {
    if (!selected_ && !hovered_) return;
    const gfx::RectF bounds(GetLocalBounds());
    const CommandBarPalette& p = Palette();
    if (!p.prism) {
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(selected_ ? p.selected : SkColorSetA(p.selected, 0x40));
      gfx::RectF row = bounds;
      row.Inset(gfx::InsetsF::VH(0, 2));
      canvas->DrawRoundRect(row, 8, flags);
      if (selected_ && p.look.selection_edge) PaintAccentEdge(canvas, row);
      return;
    }
    // A soft rounded plate in the Space's accent, inset from the panel's edges.
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(p.accent, selected_ ? kStyle.selected_alpha : kStyle.hover_alpha));
    gfx::RectF row = bounds;
    row.Inset(gfx::InsetsF::VH(1, 6));
    canvas->DrawRoundRect(row, kStyle.row_radius, flags);
    if (selected_ && p.look.selection_edge) PaintAccentEdge(canvas, row);
  }
  bool OnMousePressed(const ui::MouseEvent& event) override {
    return event.IsOnlyLeftMouseButton();
  }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (event.IsOnlyLeftMouseButton() && HitTestPoint(event.location()))
      activate_.Run(this);
  }
  // Selection follows real pointer movement, not rows rebuilt under a still
  // pointer while typing.
  void OnMouseMoved(const ui::MouseEvent& event) override {
    if (!hovered_) {
      hovered_ = true;
      SchedulePaint();
    }
    gfx::Point at = event.location();
    views::View::ConvertPointToScreen(this, &at);
    hover_.Run(this, at);  // the selected row too: pointing at it is a choice
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    hovered_ = false;
    SchedulePaint();
  }

 private:
  static views::Label* AddLabel(views::View* parent, const std::u16string& text,
                                int size, gfx::Font::Weight weight, SkColor color) {
    auto* label = parent->AddChildView(std::make_unique<views::Label>(text));
    label->SetFontList(Font(size, weight));
    label->SetEnabledColor(color);
    label->SetAutoColorReadabilityEnabled(false);
    label->SetSubpixelRenderingEnabled(false);
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    label->SetElideBehavior(gfx::ELIDE_TAIL);
    label->GetViewAccessibility().SetIsIgnored(true);
    return label;
  }

  // The accent bar at the start of the selected row's plate (bar_selection = "edge").
  static void PaintAccentEdge(gfx::Canvas* canvas, const gfx::RectF& row) {
    FillPrismRect(canvas, gfx::RectF(row.x(), row.y() + 8, 2, row.height() - 16), Palette().accent);
  }

  HoverCallback hover_;
  Callback activate_;
  raw_ptr<views::ImageView> icon_ = nullptr;
  std::vector<raw_ptr<views::ImageView>> split_icon_views_;
  raw_ptr<views::Label> title_ = nullptr;
  std::vector<raw_ptr<views::Label>> title_labels_;  // title_, or each page's title of a split view
  raw_ptr<views::Label> detail_ = nullptr;
  raw_ptr<views::Label> hint_ = nullptr;
  bool selected_ = false;
  bool hovered_ = false;
};
BEGIN_METADATA(CommandBarRowView)
END_METADATA

class CommandBarContents : public views::View {
  METADATA_HEADER(CommandBarContents, views::View)

 public:
  CommandBarContents() {
    SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(kStyle.padding)));
  }
  void SetPanelWidth(int width) {
    if (width == width_) return;
    width_ = width;
    PreferredSizeChanged();
  }

  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override {
    return gfx::Size(width_, CommandBarPanelHeight(kStyle.field_height, kStyle.padding));
  }
  // The bubble frame is transparent; this view paints the whole panel (crescent/command_bar_look.h).
  void OnPaintBackground(gfx::Canvas* canvas) override { PaintCommandBarPanel(canvas, gfx::RectF(GetLocalBounds()), Palette().look); }
  // The bar's look changed while it is open: its corners may be others.
  void LookChanged() {
    SetClipPath(Shape(gfx::RectF(GetLocalBounds())));
    SchedulePaint();
  }
  // Rows and the field are clipped to the panel shape.
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    SetClipPath(Shape(gfx::RectF(GetLocalBounds())));
  }
  static SkPath Shape(const gfx::RectF& bounds) {
    const float radius = Palette().look.radius;
    return SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(bounds), radius, radius));
  }
  // Read by tools/chromium-bar-look-live-smoke.mjs only.
  std::u16string GetLook() const { return CommandBarLookText(Palette().look); }

 private:
  int width_ = kStyle.width;
};
BEGIN_METADATA(CommandBarContents)
ADD_READONLY_PROPERTY_METADATA(std::u16string, Look)
END_METADATA

// Bubble frame and placement; contents and behaviour belong to CommandBar.
class CommandBarBubble : public views::BubbleDialogDelegate, public display::DisplayObserver {
 public:
  CommandBarBubble(views::View* anchor, base::RepeatingClosure anchor_changed)
      : views::BubbleDialogDelegate(anchor, views::BubbleBorder::FLOAT,
                                    views::BubbleBorder::NO_SHADOW),
        anchor_changed_(std::move(anchor_changed)) {
    SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
    set_margins(gfx::Insets());
    SetShowCloseButton(false);
    SetShowTitle(false);
    SetTitle(u"Command Bar");
    SetAccessibleTitle(u"Command Bar");
    // The frame draws nothing and the contents paint the rounded panel.
    // Without a views shadow, macOS gives this translucent window a native
    // shadow that follows the painted shape.
    set_corner_radius(0);
    set_shadow(views::BubbleBorder::NO_SHADOW);
    SetBackgroundColor(SK_ColorTRANSPARENT);
    set_border_style({.draw_border_stroke = false});
    set_adjust_if_offscreen(false);
    set_highlight_button_when_shown(false);
    set_focus_traversable_from_anchor_view(false);
    set_close_on_deactivate(true);
  }

  gfx::Rect GetBubbleBounds() override {
    const gfx::Rect bounds = views::BubbleDialogDelegate::GetBubbleBounds();
    const gfx::Rect anchor = GetAnchorRect();
    if (!anchor_widget() || anchor.IsEmpty()) return bounds;
    const gfx::Rect window = anchor_widget()->GetWindowBoundsInScreen();
    return PlaceCommandBar(window, anchor.CenterPoint().x(), bounds.size(),
                           display::Screen::Get()->GetDisplayMatching(window).work_area(),
                           kStyle.edge);
  }

  // Window moves and resizes already reach OnAnchorBoundsChanged. The work
  // area can also change around a stationary window, e.g. when the dock moves.
  void OnDisplayMetricsChanged(const display::Display& display, uint32_t changed) override {
    if (!(changed & (DISPLAY_METRIC_WORK_AREA | DISPLAY_METRIC_BOUNDS)) || !anchor_widget()) return;
    const gfx::Rect window = anchor_widget()->GetWindowBoundsInScreen();
    if (display.id() == display::Screen::Get()->GetDisplayMatching(window).id())
      OnAnchorBoundsChanged();
  }

  void OnAnchorBoundsChanged() override {
    anchor_changed_.Run();
    views::BubbleDialogDelegate::OnAnchorBoundsChanged();
  }

 private:
  base::RepeatingClosure anchor_changed_;
  display::ScopedDisplayObserver display_observation_{this};
};

// ---------------------------------------------------------------------------
// One open command bar.

class CommandBarHost;

class CommandBar : public AutocompleteController::Observer,
                   public views::TextfieldController,
                   public views::WidgetObserver {
 public:
  struct Targets {
    base::WeakPtr<tabs::TabInterface> target;      // Navigated on Enter.
    base::WeakPtr<tabs::TabInterface> blank_pane;  // Discarded if untouched.
    base::WeakPtr<tabs::TabInterface> origin;      // Re-activated on discard.
  };

  // `typed` is text typed or pasted before the bar opened (on the Start
  // Page); pasted text isn't completed inline. `bound_entry` is the entry of
  // commands.jsonc a key opened the bar for, and `bound_word` the (folded) word
  // that was typed for it: while the first word typed is still that word the
  // entry leads the others the word finds (CommandEntryBoundTo).
  CommandBar(CommandBarHost* host, BrowserWindowInterface* browser, Mode mode, Targets targets,
             std::u16string typed = {}, bool pasted = false, std::string bound_entry = {}, std::u16string bound_word = {});
  ~CommandBar() override;
  CommandBar(const CommandBar&) = delete;
  CommandBar& operator=(const CommandBar&) = delete;

  bool Show();
  // Closes without committing (Esc, click away, mode switch) or after commit.
  void Close(bool committed);
  Mode mode() const { return mode_; }
  bool closing() const { return closing_; }
  tabs::TabInterface* target() const { return targets_.target.get(); }
  // Adds text typed or pasted elsewhere (the Start Page, before the bar had
  // the keyboard) to what the bar holds.
  void Type(const std::u16string& text, bool pasted);
  // mode.show: the bar lists the actions with "Mode: " typed.
  void ShowModes() {
    if (const auto choice = KeywordFor(u"@actions")) EnterKeyword(*choice, u"Mode: ");
  }
  // A mode was switched, added or renamed elsewhere while the bar is open: its rows are made again.
  void OnModesChanged();

  // AutocompleteController::Observer:
  void OnResultChanged(AutocompleteController* controller, bool default_match_changed) override;
  // views::TextfieldController:
  void ContentsChanged(views::Textfield* sender, const std::u16string& new_contents) override;
  bool HandleKeyEvent(views::Textfield* sender, const ui::KeyEvent& event) override;
  void OnAfterPaste() override;
  // views::WidgetObserver: the parent window can destroy the bubble's native
  // widget (and its views) before this object; forget them first.
  void OnWidgetDestroying(views::Widget* widget) override;

 private:
  bool NavigatesTarget() const { return mode_ != Mode::kNewTab; }
  bool NewTabContext() const { return mode_ != Mode::kCurrentURL; }
  // In keyword mode the bar always searches (even with nothing typed yet).
  bool IsZeroState() const {
    return scope_ == BarScope::kNone && (user_text_.empty() || (!edited_ && user_text_ == prefill_));
  }
  // Keyword search (crescent/command_bar_scope.h).
  struct KeywordChoice {
    BarScope scope = BarScope::kNone;
    std::u16string keyword, label, placeholder;
  };
  std::optional<KeywordChoice> KeywordFor(std::u16string_view word) const;
  bool KeywordSpaceTriggering() const;
  void EnterKeyword(const KeywordChoice& choice, std::u16string rest);
  void LeaveKeyword(bool restore_keyword);
  void UpdateKeywordHint();
  bool IsExcluded(const tabs::TabInterface* tab) const;
  metrics::OmniboxEventProto::PageClassification PageClassification() const;
  views::View* AnchorView();
  void UpdateWidth();
  void StartQuery(bool prevent_inline);
  // The bar shows the rows of a provider in its own list only: not in a scope, and not in a split pane's bar, which offers no entry.
  bool ShowsProviderRows() const { return scope_ == BarScope::kNone && mode_ != Mode::kSplitPane && mode_ != Mode::kNeighbourPane; }
  // Asks the provider the typed text names, or drops the one that was asked (crescent/command_providers.h).
  void UpdateProviderQuery();
  // A provider's answer came in: the list is made again.
  void OnProviderRows();
  // Makes the rows again. Which one is selected then is decided in crescent/command_bar_selection.h.
  void BuildRows(BarRefresh why);
  // What `row` is and what Return does with it, as things are now: two rows that would do another thing never have the same.
  std::string IdentityOf(const Row& row) const;
  // The first of `rows` that is the row to stay selected (keep_), or none.
  std::optional<size_t> KeptIn(const std::vector<Row>& rows) const;
  // New results: the rows are made again, as the refresh when one is waiting, so that results never bring in what a file changed.
  void ShowResults();
  void AppendZeroStateRows(std::vector<Row>* rows);
  void AppendTypedRows(std::vector<Row>* rows);
  Row MatchRow(const AutocompleteMatch& match) const;
  AutocompleteMatch SiteMatch(const GURL& page, const std::string& site) const;
  std::optional<AutocompleteMatch> TypedSearch(TemplateURLService* service) const;
  Row TabRow(tabs::TabInterface* tab, bool zero_state) const;
  std::vector<Row> ActionRows(std::u16string_view query, size_t limit,
                              std::vector<int>* scores) const;
  // Whether the built-in command or action `command` can run in this window now (the checks ActionRows has always made).
  bool ActionAvailable(int command) const;
  // Whether the ordinary lists of this bar (ActionRows) offer the registered command: an action of the bar's table when it can run, any other command of the shortcut catalog
  // only where CatalogCommandOffered says. A row of a group is offered under exactly this rule, in every mode of the bar.
  bool CommandOfferedHere(const RegisteredTarget& target) const;
  // menus.toml (crescent/menu_file_entries.h): the rows of the group `group` ("" is the top level) that the typed text finds, appended to `rows`; the number added.
  // The top level and the groups are listed only in @actions and a group's own scope, and found by typed text anywhere ActionRows is used.
  size_t AppendMenuRows(std::string_view group, std::u16string_view query, std::vector<Row>* rows, std::vector<int>* found) const;
  // The rows of the group the bar is in (BarScope::kMenu), every one of them: the bar's list scrolls.
  std::vector<Row> MenuRows(std::u16string_view query, std::vector<int>* scores) const;
  // Whether the command a row of a group names can run here and now, and what it is called.
  MenuRowFacts MenuFactsFor(const config::MenuNode& node) const;
  // The group `group` is entered (with `rest` typed in it), from the top level or from @actions. Backspace in an empty field leaves one level, Escape the menu.
  void EnterMenuGroup(const std::string& group, std::u16string rest);
  void LeaveMenuGroup(bool all);
  void ShowMenuScope(std::u16string rest);
  // The pill, the placeholder and the spoken text of the group the bar is in, as the file names it now.
  void ShowMenuLabels();
  // A new scope starts with its first row selected: nothing of the list before it, and no move of the person's, is kept.
  void ResetSelection();
  // The list the selected row was in is gone: nothing is selected until the person acts (BarSelection::lost).
  void LoseSelection();
  // menus.toml changed (or was read) while the bar is open.
  void OnMenusChanged();
  // Gives the parts that keep a colour of their own the ones of Palette(), as the bar opens and when they change.
  void ShowPalette();
  // The look of a Space of this Profile may have changed (empty: of any), or the window shows another Space now: an open bar is painted again when its own did.
  void OnLookChanged(const base::FilePath& profile_path, const std::string& space);
  // The rows are made again once for all that changed together: one save of commands.jsonc changes the entries and then the menus, in one task. Until then no row runs.
  void ScheduleRefresh();
  void RefreshNow();
  // Runs the row that had this identity when it was clicked, if it is still there after the refresh that was waiting.
  void RunRowIfStillThere(std::string identity);
  // The person chose this row, with a key or the pointer.
  void ChooseRow(int index, bool announce);
  // Spaces and folders whose name matches `query`.
  std::vector<Row> PlaceRows(std::u16string_view query, size_t limit,
                             std::vector<int>* scores) const;
  void OpenPlace(const std::string& space, const std::string& folder);
  void OpenPendingSplit(const std::string& split);
  // The entries of commands.jsonc that `query` (the field's text, folded) finds, as rows of ActionRows.
  void AppendUserCommandRows(std::u16string_view query, std::vector<Row>* rows, std::vector<int>* found) const;
  void RunUserCommand(const Row& row);
  void RunModPanelRow(std::string id);
  void RunModeRow(std::string id);
  void AppendBoostCommandRows(std::u16string_view query, std::vector<Row>* rows, std::vector<int>* found) const;
  // commands.jsonc changed (or was read) while the bar is open: the rows are made again from the entries as they are now.
  void OnCommandEntriesChanged();
  void RebuildRowViews();
  void MaybeInlineAutocomplete();
  bool AcceptInline();
  void Select(int index, bool announce);
  void Move(int delta);
  int IndexOf(const CommandBarRowView* row) const;
  void OnRowHovered(CommandBarRowView* row, const gfx::Point& at);
  void OnRowActivated(CommandBarRowView* row);
  void RunRow(int index);
  void RunVerbatim();
  // `learn`: remember that the typed text led to `match` (false for an entry of commands.jsonc, whose text is not a search).
  void Navigate(const AutocompleteMatch& match,
                CommandBarDestination destination = CommandBarDestination::kDefault, bool learn = true);
  // Where Enter opens a page now, given the held modifiers and the mode.
  CommandBarDestination Destination() const;
  void UpdateDestinationHints();
  // Remembers that the typed text led to `match` (the omnibox shortcuts
  // store: this Profile only, never in Incognito, cleared with history).
  void Learn(const AutocompleteMatch& match);
  void SwitchToTab(base::WeakPtr<tabs::TabInterface> tab);
  void RunAction(int command, bool left);
  void DiscardBlankPane();
  void OnWidgetClosed(views::Widget::ClosedReason reason);
  void OnFavicon(int generation, size_t index, const favicon_base::FaviconImageResult& result);
  void OnSplitFavicon(int generation, size_t index, size_t pane, const favicon_base::FaviconImageResult& result);

  const raw_ptr<CommandBarHost> host_;
  const base::WeakPtr<BrowserWindowInterface> browser_;
  const Mode mode_;
  const Targets targets_;
  std::u16string prefill_;
  std::u16string user_text_;
  std::u16string inline_;
  // The entry of commands.jsonc a key opened the bar for and the word typed for it; the id goes when the first word typed is no longer that word.
  std::string bound_entry_id_;
  std::u16string bound_entry_word_;
  // The engine or scope the bar searches alone (shown as the pill), and the
  // text it is searched with is `keyword_` + " " + `user_text_`.
  BarScope scope_ = BarScope::kNone;
  std::u16string keyword_;
  // In a group of menus.toml (scope_ is kMenu): the groups entered.
  MenuGroupPath menu_path_;  // also holds what the bar was in before the first group, which leaving the menu gives back
  raw_ptr<views::Label> pill_ = nullptr;
  raw_ptr<views::Label> hint_ = nullptr;  // "Tab: Search YouTube"
  bool edited_ = false;
  bool prevent_inline_ = true;
  // The first text came from a paste: no inline completion for it.
  bool pasted_ = false;
  // The change being reported is a paste into the field (cleared by the next
  // change or key press).
  bool pasting_ = false;
  bool user_moved_ = false;      // BarSelection::chosen
  bool selection_lost_ = false;  // BarSelection::lost
  bool selection_fresh_ = true;  // BarSelection::fresh
  std::string keep_;     // while rows are made: the identity of the row that is to stay selected, which keeps a place in the list
  std::string deleted_;  // the identity of the row the person deleted last with this text
  BarPointer pointer_;
  bool refresh_pending_ = false;  // ScheduleRefresh was asked and RefreshNow has not run
  bool menus_changed_ = false;    // ... and menus.toml is among what changed
  bool committed_ = false;
  bool closing_ = false;
  bool widget_destroying_ = false;
  int selected_ = -1;
  // Modifiers held (from the last key event), for open-with destinations.
  int modifier_flags_ = 0;
  std::u16string active_descendant_key_;  // selected row last exposed to a11y
  int generation_ = 0;
  size_t max_rows_ = kCommandBarMaxResults;
  std::vector<Row> rows_;
  std::vector<raw_ptr<CommandBarRowView>> row_views_;

  ChromeAutocompleteSchemeClassifier scheme_classifier_;
  std::unique_ptr<AutocompleteController> autocomplete_;
  AutocompleteInput input_;
  base::CancelableTaskTracker favicon_tracker_;

  raw_ptr<CommandBarContents> contents_ = nullptr;
  raw_ptr<CommandBarField> field_ = nullptr;
  raw_ptr<views::View> separator_ = nullptr;
  raw_ptr<views::ScrollView> scroll_ = nullptr;
  raw_ptr<views::View> list_ = nullptr;
  // The delegate must outlive the widget it creates.
  std::unique_ptr<CommandBarBubble> delegate_;
  std::unique_ptr<views::Widget> widget_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> widget_observation_{this};
  base::CallbackListSubscription entries_subscription_;
  base::CallbackListSubscription files_subscription_;
  base::CallbackListSubscription menus_subscription_;
  base::CallbackListSubscription mod_panels_subscription_;
  base::CallbackListSubscription modes_subscription_;
  base::CallbackListSubscription look_subscription_;
  std::string look_space_;   // the Space whose look the bar shows (LookSpace)
  std::string modes_shown_;  // what the rows were made from (ModesShown)
  ProviderSession provider_session_{&CommandProviders::Get()};
  base::WeakPtrFactory<CommandBar> weak_{this};
};

// Per-window owner: one bar at a time; closed bars are destroyed on a later
// task so no widget or view is deleted while its own event handler runs.
class CommandBarHost {
 public:
  explicit CommandBarHost(BrowserWindowInterface* browser) : browser_(browser) {}
  ~CommandBarHost() = default;
  CommandBarHost(const CommandBarHost&) = delete;
  CommandBarHost& operator=(const CommandBarHost&) = delete;

  CommandBar* bar() { return bar_ && !bar_->closing() ? bar_.get() : nullptr; }

  void Open(Mode mode, CommandBar::Targets targets, std::u16string typed = {},
            bool pasted = false, std::string bound_entry = {}, std::u16string bound_word = {}) {
    if (auto* open = bar()) open->Close(false);
    bar_ = std::make_unique<CommandBar>(this, browser_, mode, std::move(targets), std::move(typed),
                                        pasted, std::move(bound_entry), std::move(bound_word));
    // Show() can close the bubble, which retires bar_ into retired_.
    auto* bar = bar_.get();
    if (!bar->Show() && !bar->closing()) bar->Close(false);
  }

  void Retire(CommandBar* bar) {
    if (bar_.get() != bar) return;
    retired_.push_back(std::move(bar_));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&CommandBarHost::DeleteRetired, weak_.GetWeakPtr()));
  }

 private:
  void DeleteRetired() { retired_.clear(); }

  const raw_ptr<BrowserWindowInterface> browser_;
  std::unique_ptr<CommandBar> bar_;
  std::vector<std::unique_ptr<CommandBar>> retired_;
  base::WeakPtrFactory<CommandBarHost> weak_{this};
};

void OpenSplitPane(BrowserWindowInterface* browser, bool left);

CommandBar::CommandBar(CommandBarHost* host, BrowserWindowInterface* browser,
                       Mode mode, Targets targets, std::u16string typed, bool pasted,
                       std::string bound_entry, std::u16string bound_word)
    : host_(host),
      browser_(browser->GetWeakPtr()),
      mode_(mode),
      targets_(std::move(targets)),
      scheme_classifier_(browser->GetProfile()) {
  Palette() = MakePalette(browser);
  look_space_ = LookSpace(browser);
  look_subscription_ = SubscribeShownLookChanged(base::BindRepeating(&CommandBar::OnLookChanged, weak_.GetWeakPtr()));
  if (mode_ == Mode::kCurrentURL && targets_.target) {
    const GURL url = ShownPageURL(targets_.target.get());
    if (!IsNewTabLike(url)) prefill_ = DisplayURL(url);
  }
  user_text_ = prefill_;
  entries_subscription_ = CommandFileEntries::Get().Subscribe(base::BindRepeating(&CommandBar::OnCommandEntriesChanged, weak_.GetWeakPtr()));
  // local/paths.toml too: it decides where a place that an entry names is.
  files_subscription_ = CommandFileEntries::Get().SubscribeFiles(base::BindRepeating(&CommandBar::OnCommandEntriesChanged, weak_.GetWeakPtr()));
  menus_subscription_ = MenuFileEntries::Get().Subscribe(base::BindRepeating(&CommandBar::OnMenusChanged, weak_.GetWeakPtr()));
  // A mod that goes in this Profile takes its row along, whatever other Profiles have.
  mod_panels_subscription_ = SubscribeToModPanels(browser_.get(), base::BindRepeating(&CommandBar::OnCommandEntriesChanged, weak_.GetWeakPtr()));
  if (ConfigService* service = ConfigService::Get()) {
    modes_shown_ = ModesShown(*service);
    modes_subscription_ = service->Subscribe(base::BindRepeating(&CommandBar::OnModesChanged, weak_.GetWeakPtr()));
  }
  if (!typed.empty()) {
    user_text_ = std::move(typed);
    edited_ = true;
    pasted_ = pasted;
  }
  bound_entry_id_ = std::move(bound_entry);
  bound_entry_word_ = std::move(bound_word);
  AutocompleteControllerConfig config;
  // Explicit, AI-free provider set (no embeddings, contextual search,
  // documents, enterprise aggregator, AIM or default-provider expansion).
  // Unscoped open-tab suggestions stay off: this window's tabs are ranked
  // as Crescent rows; the provider still serves the @tabs keyword.
  // RecentlyClosedTabs is omitted: in 157 it is an unfinished placeholder
  // that returns https://google.com at relevance 2000 for every input.
  using Type = AutocompleteProvider::Type;
  config.provider_types =
      static_cast<int>(Type::kHistoryQuick) | static_cast<int>(Type::kHistoryUrl) |
      static_cast<int>(Type::kBookmark) | static_cast<int>(Type::kShortcuts) |
      static_cast<int>(Type::kOpenTab) | static_cast<int>(Type::kSearch) |
      static_cast<int>(Type::kKeyword) | static_cast<int>(Type::kBuiltin) |
      // "@" offers the scopes (@tabs, @history, @bookmarks; AI ones are
      // filtered out by IsPresentable).
      static_cast<int>(Type::kFeaturedSearch) |
      // No remote zero-suggest: the empty bar shows local tabs, pins and
      // history only, and Cmd+L never sends the current URL to the engine.
      static_cast<int>(Type::kZeroSuggestLocalHistory);
  config.unscoped_open_tab_suggestions = false;
  config.disable_ml = true;
  config.show_iph_matches = false;
  autocomplete_ = std::make_unique<AutocompleteController>(
      std::make_unique<ChromeAutocompleteProviderClient>(browser->GetProfile()), config);
  autocomplete_->AddObserver(this);
}

CommandBar::~CommandBar() {
  widget_observation_.Reset();
  favicon_tracker_.TryCancelAll();
  if (autocomplete_) {
    autocomplete_->RemoveObserver(this);
    autocomplete_->Stop(AutocompleteStopReason::kClobbered);
  }
  if (field_) field_->SetController(nullptr);
  row_views_.clear();
  field_ = nullptr;
  pill_ = nullptr;
  hint_ = nullptr;
  separator_ = nullptr;
  list_ = nullptr;
  scroll_ = nullptr;
  contents_ = nullptr;
  widget_.reset();
  delegate_.reset();
}

bool CommandBar::IsExcluded(const tabs::TabInterface* tab) const {
  const auto is_excluded = [&](const tabs::TabInterface* page) {
    return page == targets_.target.get() || page == targets_.blank_pane.get() ||
           (browser_ && page == browser_->GetTabStripModel()->GetActiveTab());
  };
  if (is_excluded(tab)) return true;
  // The split view the bar was opened over is not offered either: any of its pages is that split view.
  if (tab->IsSplit())
    for (auto* page : SplitPages(const_cast<tabs::TabInterface*>(tab)))
      if (is_excluded(page)) return true;
  return false;
}

metrics::OmniboxEventProto::PageClassification CommandBar::PageClassification() const {
  // New tab, split pane and blank window are new-page contexts; Cmd+L edits
  // the current page's URL.
  return NewTabContext() || prefill_.empty()
             ? metrics::OmniboxEventProto::INSTANT_NTP_WITH_OMNIBOX_AS_STARTING_FOCUS
             : metrics::OmniboxEventProto::OTHER;
}

views::View* CommandBar::AnchorView() {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser_.get());
  if (!view) return nullptr;
  // Pane-targeting modes sit over that pane when it is part of a split. A
  // split created just now has not been laid out yet; lay out the split
  // container first so the new pane has its real bounds.
  if (mode_ != Mode::kNewTab && targets_.target && targets_.target->IsSplit()) {
    if (auto* multi = view->multi_contents_view()) multi->DeprecatedLayoutImmediately();
    if (views::View* pane = view->GetContentsContainerViewFor(targets_.target->GetContents());
        pane && pane->GetVisible() && pane->width() >= kStyle.min_width / 2) {
      return pane;
    }
  }
  return view->contents_container();
}

bool CommandBar::Show() {
  if (!IsNormalWindow(browser_.get())) return false;
  views::View* anchor = AnchorView();
  if (!anchor || !anchor->GetWidget()) return false;
  delegate_ = std::make_unique<CommandBarBubble>(
      anchor, base::BindRepeating(&CommandBar::UpdateWidth, weak_.GetWeakPtr()));

  auto contents = std::make_unique<CommandBarContents>();
  auto field = std::make_unique<CommandBarField>(base::BindRepeating(
      [](base::WeakPtr<CommandBar> bar) {
        if (bar && bar->field_)
          bar->ContentsChanged(bar->field_, std::u16string(bar->field_->GetText()));
      },
      weak_.GetWeakPtr()));
  field->SetController(this);
  field->ShowPlaceholder(kPlaceholder);
  field->SetFontList(Font(kStyle.field_font));
  field->SetBackgroundColor(SK_ColorTRANSPARENT);
  field->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, kStyle.field_inset)));
  field->SetPreferredSize(gfx::Size(kStyle.width, kStyle.field_height));
  field->GetViewAccessibility().SetName(u"Search or Enter URL");
  field->GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kListbox);
  field->SetText(user_text_);
  // The field's row: the keyword pill, the field, the "Tab to search" hint.
  auto* field_row = contents->AddChildView(std::make_unique<views::View>());
  auto* field_layout = field_row->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 0));
  field_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  pill_ = field_row->AddChildView(std::make_unique<views::Label>());
  pill_->SetFontList(Font(kStyle.field_font - 2));
  pill_->SetEnabledColor(SK_ColorWHITE);
  pill_->SetAutoColorReadabilityEnabled(false);
  pill_->SetSubpixelRenderingEnabled(false);
  pill_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(3, 8)));
  pill_->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(0, kStyle.field_inset, 0, 0));
  pill_->SetVisible(false);
  field->SetPreferredSize(gfx::Size(1, kStyle.field_height));
  field_ = field_row->AddChildView(std::move(field));
  field_layout->SetFlexForView(field_, 1);
  views::FocusRing::Remove(field_);
  hint_ = field_row->AddChildView(std::make_unique<views::Label>());
  hint_->SetFontList(Font(kStyle.field_font - 4));
  hint_->SetAutoColorReadabilityEnabled(false);
  hint_->SetSubpixelRenderingEnabled(false);
  hint_->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(0, 0, 0, kStyle.field_inset));
  hint_->SetVisible(false);
  UpdateKeywordHint();

  separator_ = contents->AddChildView(std::make_unique<views::View>());
  separator_->SetPreferredSize(gfx::Size(1, kCommandBarSeparatorHeight));
  separator_->SetVisible(false);

  // The list scrolls on a layer, which the clip of the contents does not reach: ShowPalette rounds that layer's own corners.
  scroll_ = contents->AddChildView(std::make_unique<views::ScrollView>(views::ScrollView::ScrollWithLayers::kEnabled));
  UseSubtleScrollBars(scroll_, SkColor(Palette().title));  // never shown (kHiddenButEnabled), so it keeps this colour
  scroll_->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
  scroll_->SetVerticalScrollBarMode(views::ScrollView::ScrollBarMode::kHiddenButEnabled);
  scroll_->SetBackgroundColor(std::nullopt);
  scroll_->SetDrawOverflowIndicator(false);
  scroll_->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(kStyle.padding, 0, 0, 0));
  scroll_->ClipHeightTo(kCommandBarListHeight, kCommandBarListHeight);
  list_ = scroll_->SetContents(std::make_unique<views::View>());
  list_->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kVertical, gfx::Insets(), kCommandBarRowSpacing));
  list_->GetViewAccessibility().SetRole(ax::mojom::Role::kListBox);
  list_->GetViewAccessibility().SetName(u"Command Bar suggestions");
  scroll_->SetVisible(false);

  contents_ = delegate_->SetContentsView(std::move(contents));
  delegate_->SetInitiallyFocusedView(field_);
  UpdateWidth();

  widget_ = views::BubbleDialogDelegate::CreateBubble(
      delegate_.get(), base::BindOnce(&CommandBar::OnWidgetClosed, weak_.GetWeakPtr()));
  if (!widget_) return false;
  widget_observation_.Observe(widget_.get());
  ShowPalette();
  // Text typed on the Start Page completes inline, as typing in the bar
  // does. The first pass can add the completion at once, so the caret goes
  // after the typed text first.
  if (edited_) field_->SetSelectedRange(gfx::Range(user_text_.size()));
  // Where the pointer rests as the bar opens is no choice.
  const gfx::Point pointer = display::Screen::Get()->GetCursorScreenPoint();
  pointer_.Moved(pointer.x(), pointer.y());
  StartQuery(/*prevent_inline=*/!edited_ || pasted_);
  widget_->Show();
  if (!field_ || closing_) return !closing_;
  field_->RequestFocus();
  if (edited_) {
    // The completion stays selected, so the next key replaces it.
    field_->SetSelectedRange(gfx::Range(user_text_.size(), user_text_.size() + inline_.size()));
  } else if (!prefill_.empty()) {
    field_->SelectAll(false);
  }
  return true;
}

void CommandBar::ShowPalette() {
  pill_->SetBackground(views::CreateRoundedRectBackground(Palette().accent, 6));
  separator_->SetBackground(views::CreateSolidBackground(Palette().line));
  field_->ShowColours();
  hint_->SetEnabledColor(Palette().hint);
  const float corner = CommandBarListRadius(Palette().look, kStyle.padding);
  scroll_->SetViewportRoundedCornerRadius(gfx::RoundedCornersF(0, 0, corner, corner));
  // Arc-style dark glass in both system themes: what is still themed (the
  // selected text) resolves against the dark palette.
  widget_->SetColorModeOverride(Palette().dark ? ui::ColorProviderKey::ColorMode::kDark
                                               : ui::ColorProviderKey::ColorMode::kLight);
}

void CommandBar::OnLookChanged(const base::FilePath& profile_path, const std::string& space) {
  if (closing_ || !browser_ || !contents_ || !widget_ || browser_->GetProfile()->GetOriginalProfile()->GetPath() != profile_path) return;
  const std::string active = LookSpace(browser_.get());
  if (!CommandBarFollows(space, active, look_space_)) return;
  look_space_ = active;
  const CommandBarPalette now = MakePalette(browser_.get());
  if (now == Palette()) return;
  Palette() = now;
  ShowPalette();
  contents_->LookChanged();
  // The rows took their colours as they were made. They are made again as for a change of commands.jsonc: on a task of its own, with the selected row kept.
  ScheduleRefresh();
}

void CommandBar::Type(const std::u16string& text, bool pasted) {
  if (!field_ || closing_ || text.empty()) return;
  // Replaces an inline completion, as a key typed in the field would.
  const std::u16string next = user_text_ + text;
  field_->SetText(next);
  field_->SetSelectedRange(gfx::Range(next.size()));
  if (!pasted) {
    ContentsChanged(field_, next);
    return;
  }
  // A paste is never completed inline, as in the address bar.
  edited_ = true;
  inline_.clear();
  user_text_ = next;
  ResetSelection();
  StartQuery(/*prevent_inline=*/true);
}

void CommandBar::UpdateWidth() {
  if (!contents_ || !delegate_) return;
  views::View* anchor = delegate_->GetAnchorView();
  // The Start Page draws its field this wide too (start_page_policy.h).
  contents_->SetPanelWidth(anchor ? CommandBarWidthFor(anchor->width()) : kStyle.width);
  if (anchor) {
    // Retain up to eight results, fewer in short page areas. The viewport
    // always reserves five rows and scrolls to expose the rest.
    const int room = static_cast<int>(anchor->height() * (1 - kCommandBarCenterFraction)) -
                     kStyle.field_height - 2 * kStyle.padding - kStyle.edge;
    max_rows_ = std::clamp(room / (kCommandBarRowHeight + kCommandBarRowSpacing),
                           3, kCommandBarMaxResults);
  }
}

void CommandBar::UpdateProviderQuery() {
  if (!browser_ || closing_) return;
  CommandMatchOptions options = EntryMatchOptions(browser_.get());
  options.provider_rows = ShowsProviderRows() && !IsZeroState();
  auto* active = browser_->GetTabStripModel()->GetActiveTab();
  ProviderContext context;
  context.places = base::BindRepeating(
      [](base::WeakPtr<CommandBar> bar) { return bar && bar->browser_ ? CommandPlaces(bar->browser_.get()) : config::CommandContext(); }, weak_.GetWeakPtr());
  context.private_window = options.off_the_record;
  // No program starts while an input method composes text in the field.
  context.composing = base::BindRepeating([](base::WeakPtr<CommandBar> bar) { return bar && bar->field_ && bar->field_->IsIMEComposing(); }, weak_.GetWeakPtr());
  provider_session_.Ask(CommandFileEntries::Get().entries(), user_text_, CommandPageURL(active ? PageURL(active) : GURL()), &MenuFileEntries::Get().resolved(), options,
                        std::move(context), base::BindRepeating(&CommandBar::OnProviderRows, weak_.GetWeakPtr()));
}

void CommandBar::OnProviderRows() {
  if (closing_ || !field_ || !list_) return;
  ShowResults();
}

void CommandBar::ShowResults() {
  if (refresh_pending_) RefreshNow();
  else BuildRows(BarRefresh::kResults);
  MaybeInlineAutocomplete();
}

void CommandBar::StartQuery(bool prevent_inline) {
  if (!autocomplete_ || closing_) return;
  prevent_inline_ = prevent_inline;
  UpdateProviderQuery();
  const auto page = PageClassification();
  if (scope_ == BarScope::kSpaces || scope_ == BarScope::kActions || scope_ == BarScope::kMenu) {
    autocomplete_->Stop(AutocompleteStopReason::kClobbered);
    BuildRows(BarRefresh::kResults);
    return;
  }
  if (scope_ != BarScope::kNone) {
    // As Chromium's omnibox: "<keyword> <text>" in keyword mode.
    const std::u16string text = keyword_ + u" " + user_text_;
    input_ = AutocompleteInput(text, text.size(), page, scheme_classifier_,
                               base::FeatureList::IsEnabled(omnibox::kDefaultTypedNavigationsToHttps));
    input_.set_in_keyword_mode(true);
    input_.set_allow_exact_keyword_match(true);
    input_.set_prevent_inline_autocomplete(true);
    prevent_inline_ = true;
    autocomplete_->Start(input_);
    return;
  }
  if (IsZeroState()) {
    // On-focus (zero-suggest) request; text is the unchanged URL for Cmd+L.
    input_ = AutocompleteInput(user_text_, page, scheme_classifier_);
    input_.set_focus_type(metrics::OmniboxFocusType::INTERACTION_FOCUS);
  } else {
    input_ = AutocompleteInput(
        user_text_, user_text_.size(), page, scheme_classifier_,
        base::FeatureList::IsEnabled(omnibox::kDefaultTypedNavigationsToHttps));
    input_.set_prevent_inline_autocomplete(prevent_inline);
    // As Chromium's omnibox outside keyword mode: a typed keyword ("@tabs",
    // "yt cats") isn't searched with until Tab enters it. (With exact keyword
    // matches allowed, the keyword and featured-search providers both offer
    // "@tabs", which Chromium's controller refuses with a CHECK.)
    input_.set_allow_exact_keyword_match(false);
  }
  if (mode_ == Mode::kCurrentURL && targets_.target) {
    input_.set_current_url(ShownPageURL(targets_.target.get()));
    input_.set_current_title(TabTitle(targets_.target.get()));
  }
  autocomplete_->Start(input_);
}

void CommandBar::OnResultChanged(AutocompleteController* controller, bool) {
  if (closing_ || !field_) return;
  ShowResults();
}

// Whether a suggestion is a page the person has been on or kept, and not one the search engine proposes.
bool IsOwnPage(const AutocompleteMatch& match) {
  using Type = AutocompleteMatch::Type;
  switch (match.type) {
    case Type::kHistoryUrl:
    case Type::kHistoryTitle:
    case Type::kHistoryBody:
    case Type::kHistoryKeyword:
    case Type::kBookmarkTitle:
    case Type::kOpenTab:
      return true;
    default:
      return false;
  }
}

// The search for what was typed, with the default engine, as Chromium's own row for it is.
std::optional<AutocompleteMatch> CommandBar::TypedSearch(TemplateURLService* service) const {
  const TemplateURL* engine = service ? service->GetDefaultSearchProvider() : nullptr;
  if (!engine || !engine->SupportsReplacement(service->search_terms_data())) return std::nullopt;
  std::u16string terms;
  base::TrimWhitespace(user_text_, base::TRIM_ALL, &terms);
  AutocompleteMatch match;
  match.type = AutocompleteMatch::Type::kSearchWhatYouTyped;
  match.relevance = kCommandBarSearchScore;
  match.keyword = engine->keyword();
  match.search_terms_args = std::make_unique<TemplateURLRef::SearchTermsArgs>(terms);
  match.destination_url = GURL(engine->url_ref().ReplaceSearchTerms(*match.search_terms_args, service->search_terms_data(), nullptr));
  if (!match.destination_url.is_valid()) return std::nullopt;
  match.contents = match.fill_into_edit = terms;
  match.contents_class.emplace_back(0, ACMatchClassification::NONE);
  match.transition = ui::PAGE_TRANSITION_GENERATED;
  return match;
}

// The site itself, when the person has pages of it and none is its first page: "youtube" with pinned videos only. Opened from here it is typed, so from then on the history offers it.
AutocompleteMatch CommandBar::SiteMatch(const GURL& page, const std::string& site) const {
  AutocompleteMatch match;
  match.type = AutocompleteMatch::Type::kHistoryUrl;
  match.destination_url = WithoutUserInfo(page).GetWithEmptyPath();  // (never with a name or password of the page it comes from: the row is learned)
  match.contents = base::UTF8ToUTF16(site);
  match.contents_class.emplace_back(0, ACMatchClassification::URL);
  match.fill_into_edit = match.contents;
  match.transition = ui::PAGE_TRANSITION_TYPED;
  if (match.contents.starts_with(base::i18n::ToLower(user_text_))) match.inline_autocompletion = match.contents.substr(user_text_.size());
  return match;
}

Row CommandBar::MatchRow(const AutocompleteMatch& match) const {
  Row row;
  row.kind = RowKind::kMatch;
  row.match = match;
  row.hint = kOpenHint;
  if (AutocompleteMatch::IsSearchType(match.type)) {
    row.title = match.contents;
    row.detail = match.description.empty() ? u"Search" : match.description;
    row.icon = Icon(match.GetVectorIcon(false));
  } else {
    row.title = match.description.empty() ? match.contents : match.description;
    row.detail = match.description.empty() ? std::u16string() : match.contents;
    if (row.detail.empty() && match.destination_url.is_valid())
      row.detail = DisplayURL(match.destination_url);
    row.icon = Icon(match.GetVectorIcon(false));
    row.favicon_url = match.destination_url;
  }
  return row;
}

Row CommandBar::TabRow(tabs::TabInterface* tab, bool zero_state) const {
  // A split view is one result, standing for the page it showed last.
  tab = SplitRepresentative(tab);
  Row row;
  row.kind = tab->IsPinned() ? RowKind::kPin : RowKind::kTab;
  row.tab = tab->GetWeakPtr();
  row.title = TabTitle(tab);
  row.icon = TabIcon(tab);
  const auto space = SpaceLabel(browser_.get(), tab);
  if (tab->IsPinned()) {
    const bool stashed = IsStashed(tab->GetContents()) || IsPinUnloaded(tab);
    row.detail = stashed ? Joined(u"Stashed", space) : (space.empty() ? HostLabel(PageURL(tab)) : space);
    // Found by typing: its site too, which may be all that matched ("youtube" finds a video with a name of its own).
    if (!zero_state && (stashed || !space.empty())) row.detail = Joined(HostLabel(PageURL(tab)), row.detail);
    row.hint = stashed ? kOpenHint : kSwitchHint;
  } else {
    row.detail = zero_state ? Joined(space, Ago(tab->GetContents()->GetLastActiveTime()))
                            : Joined(space, HostLabel(PageURL(tab)));
    row.hint = kSwitchHint;
  }
  // Both pages' icons side by side and their titles joined by a thin bar, "Switch to Split View" (an unloaded pinned split view
  // opens as the sidebar's row does).
  if (tab->IsSplit()) {
    const auto pages = SplitPages(tab);
    if (pages.size() > 1) {
      for (auto* page : pages) {
        row.split_icons.push_back(TabIcon(page));
        row.split_titles.push_back(TabTitle(page));
      }
      row.title = JoinSplitTitles(row.split_titles);
      row.hint = kSwitchToSplitHint;
    }
  }
  return row;
}

// Keeps the `limit` best rows (stable on ties) and their scores.
std::vector<Row> BestRows(std::vector<Row> rows, std::vector<int> found, size_t limit,
                          std::vector<int>* scores, std::optional<size_t> kept) {
  std::vector<Row> best;
  for (size_t index : BarOrderKeeping(CommandBarMergeOrder(found, limit), limit, kept)) {
    best.push_back(std::move(rows[index]));
    if (scores) scores->push_back(found[index]);
  }
  return best;
}

bool CommandBar::ActionAvailable(int command) const {
  auto* browser = browser_.get();
  if (command == kSplitRightCommandBarCommand) {
    // Pins stay out of splits; a split pane bar already is a split.
    auto* active = browser->GetTabStripModel()->GetActiveTab();
    return !(mode_ == Mode::kSplitPane || mode_ == Mode::kNeighbourPane || !active || active->IsPinned() || active->IsSplit() ||
             !chrome::IsCommandEnabled(browser, IDC_NEW_SPLIT_TAB));
  }
  if (command == kWelcomeAction || command == kGuideAction) return !browser->GetProfile()->IsOffTheRecord();
  if (command == kModeOffAction || command == kModeShowAction) {
    // A Private window has modes as a normal one does: they are the browser's. A Guest window has none.
    const ConfigService* service = ConfigService::Get();
    if (!service || GuestWindow(browser)) return false;
    return command == kModeOffAction ? !service->active_mode_id().empty() : !service->modes().empty();
  }
  return chrome::IsCommandEnabled(browser, command);
}

std::vector<Row> CommandBar::ActionRows(std::u16string_view query, size_t limit,
                                        std::vector<int>* scores) const {
  std::vector<Row> rows;
  std::vector<int> found;
  auto* browser = browser_.get();
  const config::MenusResolved& menus = MenuFileEntries::Get().resolved();
  // @actions with nothing typed lists the top of menus.toml first: its groups, and the rows that sit outside a group.
  size_t whole = query.empty() ? AppendMenuRows("", query, &rows, &found) : 0;
  const size_t menu_rows = rows.size();
  for (const auto& spec : Actions()) {
    if (query.empty() && rows.size() - menu_rows >= limit) break;
    if (!ActionAvailable(spec.command)) continue;
    // menus.toml can rename an action or take it out of the bar; typing its own name still finds it.
    const config::MenuNode* over = MenuOverride(&menus, ActionId(spec));
    if (MenuHides(over)) continue;
    int score = 0;
    if (query.empty() && !spec.featured) continue;
    if (!query.empty()) {
      // Typing the name the registry and Settings > Shortcuts give the command finds it as well as its own name here and the title menus.toml gave it.
      const std::optional<RegisteredTarget> registered = RegisteredTargetOf(ActionId(spec));
      score = MenuNodeScore(query, over, spec.name, {spec.aliases[0], spec.aliases[1], spec.aliases[2]}, {registered ? registered->label : std::u16string_view()});
      if (!score) continue;
    }
    Row row;
    row.kind = RowKind::kAction;
    row.command = spec.command;
    row.left = spec.left;
    row.title = spec.command == kToggleSiteBlockingCommand ? SiteBlockingCommandName(browser)
                : spec.command == kToggleSuperBoostCommand  ? SuperBoostCommandName(browser)
                : spec.command == kZapSuperBoostCommand && IsSuperBoostZapping(browser) ? u"Stop Zapping"
                : spec.command == kRecordPageCommand ? RecordPageCommandName()
                                                            : std::u16string(spec.name);
    if (over && !over->title.empty()) row.title = MenuShownName(over, row.title);
    row.detail = u"Action";
    row.hint = ShortcutText(browser, spec.command, spec.left);
    row.icon = Icon(*spec.icon);
    rows.push_back(std::move(row));
    found.push_back(score);
  }
  // Typed text also finds every command in the shortcut catalog that can run
  // here and now (so the bar and Settings never drift apart).
  if (!query.empty()) {
    for (const auto& item : kSettingsShortcutCommands) {
      const int command = item.id;
      // Already offered above, the bar itself, or a Space (found by name).
      if (std::ranges::any_of(Actions(), [command](const auto& spec) {
            return spec.command == command;
          }) ||
          !CatalogCommandOffered(mode_ == Mode::kNewTab || mode_ == Mode::kCurrentURL, IsCommandBarCommand(command), command >= kGoToSpaceFirstCommand && command <= kGoToSpaceLastCommand,
                                 chrome::IsCommandEnabled(browser, command))) {
        continue;
      }
      const config::MenuNode* over = MenuOverride(&menus, item.name);
      if (MenuHides(over)) continue;
      const int score = MenuNodeScore(query, over, item.label, {});
      if (!score) continue;
      Row row;
      row.kind = RowKind::kAction;
      row.command = command;
      row.title = MenuShownName(over, item.label);
      row.detail = u"Command";
      row.hint = ShortcutText(browser, command, false);
      row.icon = Icon(vector_icons::kKeyboardIcon);
      rows.push_back(std::move(row));
      found.push_back(score);
    }
  }
  const size_t before_file = rows.size();
  // The panels and pages of the mods that are on. menus.toml can rename or hide one like an action; with nothing typed they are listed in @actions only.
  for (const PanelCommand& command : ModPanelCommandsFor(browser)) {
    if (query.empty() && scope_ != BarScope::kActions) break;
    const config::MenuNode* over = MenuOverride(&menus, command.id);
    if (MenuHides(over)) continue;
    const std::u16string name = base::UTF8ToUTF16(command.title);
    const int score = query.empty() ? 0 : MenuNodeScore(query, over, name, {});
    if (!query.empty() && !score) continue;
    Row row;
    row.kind = RowKind::kAction;
    row.command = kModPanelAction;
    row.user_id = command.id;
    row.title = MenuShownName(over, name);
    row.detail = u"Command";
    row.hint = EntryKeyText(command.id);
    row.icon = Icon(vector_icons::kKeyboardIcon);
    rows.push_back(std::move(row));
    found.push_back(score);
  }
  // One row for each mode, "Mode: Focus"; with nothing typed they are listed in @actions only.
  if (const ConfigService* service = ConfigService::Get(); service && !GuestWindow(browser_.get())) {
    for (const config::Mode& each : service->modes()) {
      if (query.empty() && scope_ != BarScope::kActions) break;
      const std::u16string name = base::StrCat({u"Mode: ", base::UTF8ToUTF16(each.title)});
      const int score = query.empty() ? 0 : MenuNodeScore(query, nullptr, name, {});
      if (!query.empty() && !score) continue;
      Row row;
      row.kind = RowKind::kAction;
      row.command = kModeRowAction;
      row.user_id = each.id;
      row.title = name;
      row.detail = each.id == service->active_mode_id() ? u"Mode \u00b7 On" : u"Mode";
      row.hint = EntryKeyText(base::StrCat({config::kModeKeyPrefix, each.id}));
      row.icon = Icon(vector_icons::kSettingsIcon);
      rows.push_back(std::move(row));
      found.push_back(score);
    }
  }
  AppendUserCommandRows(query, &rows, &found);
  AppendBoostCommandRows(query, &rows, &found);
  // Typed text also finds the groups of menus.toml (by title and alias) and its rows outside any group.
  if (!query.empty()) AppendMenuRows("", query, &rows, &found);
  // @actions lists every entry of commands.jsonc that is offered here and that the text finds, and every group of menus.toml; the bar's list scrolls, so they are not cut
  // to the rows that fit.
  whole += rows.size() - before_file;
  const std::optional<size_t> kept = KeptIn(rows);
  return BestRows(std::move(rows), std::move(found), scope_ == BarScope::kActions ? limit + whole : limit, scores, kept);
}

// What the rows of a group need from the bar: whether the command a row names can run here and now (a command that is enabled; an entry the browser runs that is
// offered for this page, which a split pane's bar does not offer), and the name it shows when the row has no title of its own, which is the command's name after
// menus.toml's own override of it.
MenuRowFacts CommandBar::MenuFactsFor(const config::MenuNode& node) const {
  MenuRowFacts facts;
  const config::MenusResolved& menus = MenuFileEntries::Get().resolved();
  const config::MenuNode* over = MenuOverride(&menus, node.command);
  if (node.target == config::MenuTarget::kEntry && config::IsModCommandId(node.command)) {
    for (const PanelCommand& command : ModPanelCommandsFor(browser_.get())) {
      if (command.id != node.command) continue;
      const std::u16string own = base::UTF8ToUTF16(command.title);
      facts.available = true;
      facts.own_name = MenuShownName(over, own);
      facts.other_names.push_back(own);
    }
    return facts;
  }
  if (node.target == config::MenuTarget::kEntry) {
    const config::CommandEntry* entry = CommandFileEntries::Get().Find(node.command);
    if (!entry || mode_ == Mode::kSplitPane || mode_ == Mode::kNeighbourPane) return facts;
    auto* active = browser_->GetTabStripModel()->GetActiveTab();
    if (const std::optional<CommandEntryMatch> row = CommandEntryListRow(*entry, active ? PageURL(active) : GURL(), CommandFileEntries::Get().entries(), EntryMatchOptions(browser_.get()))) {
      const std::u16string own = base::UTF8ToUTF16(entry->title);
      facts.available = true;
      facts.own_name = MenuShownName(over, own);
      facts.other_names.push_back(own);
      facts.needs_text = row->is_template;
    }
    return facts;
  }
  if (const std::optional<RegisteredTarget> target = RegisteredTargetOf(node.command)) {
    facts.available = CommandOfferedHere(*target);
    facts.own_name = MenuShownName(over, target->label);
    facts.other_names.emplace_back(target->label);
    const auto spec = std::ranges::find_if(Actions(), [&target](const ActionSpec& item) { return item.command == target->command && item.left == target->left; });
    if (spec != Actions().end()) facts.other_names.emplace_back(spec->name);
  }
  return facts;
}

bool CommandBar::CommandOfferedHere(const RegisteredTarget& target) const {
  const int command = target.command;
  // An action of the bar's own table: the checks it has always had.
  if (std::ranges::any_of(Actions(), [command](const ActionSpec& spec) { return spec.command == command; })) return ActionAvailable(command);
  // Any other command is the shortcut catalog's, which the ordinary lists offer by the same rule.
  const bool in_catalog = std::ranges::any_of(kSettingsShortcutCommands, [command](const auto& item) { return item.id == command; });
  return in_catalog && CatalogCommandOffered(mode_ == Mode::kNewTab || mode_ == Mode::kCurrentURL, IsCommandBarCommand(command),
                                             command >= kGoToSpaceFirstCommand && command <= kGoToSpaceLastCommand, chrome::IsCommandEnabled(browser_.get(), command));
}

size_t CommandBar::AppendMenuRows(std::string_view group, std::u16string_view query, std::vector<Row>* rows, std::vector<int>* found) const {
  // The top of the menu is listed (nothing typed) only in @actions; in a group's own scope its rows always are.
  if (query.empty() && scope_ != BarScope::kActions && scope_ != BarScope::kMenu) return 0;
  const config::MenusResolved& menus = MenuFileEntries::Get().resolved();
  if (menus.nodes.empty()) return 0;
  auto* browser = browser_.get();
  const auto facts = [this](const config::MenuNode& node) { return MenuFactsFor(node); };
  size_t added = 0;
  // The top of the menu in @actions lists the groups before the rows that sit outside any group, whatever their `order`.
  const bool groups_first = group.empty() && query.empty();
  for (MenuListedRow& listed : MenuGroupRows(menus, group, query, facts, groups_first)) {
    Row row;
    if (listed.node->kind == config::MenuNodeKind::kGroup) {
      // One row, "Work ›": Return or Tab enters it.
      row.kind = RowKind::kScope;
      row.menu_group = listed.node->id;
      row.title = listed.title + u" \u203a";
      row.detail = u"Menu";
      row.hint = u"Tab";
      row.icon = Icon(vector_icons::kSearchIcon);
    } else if (listed.node->target == config::MenuTarget::kEntry && config::IsModCommandId(listed.node->command)) {
      row.kind = RowKind::kAction;
      row.command = kModPanelAction;
      row.user_id = listed.node->command;
      row.title = listed.title;
      row.detail = u"Command";
      row.hint = EntryKeyText(listed.node->command);
      row.icon = Icon(vector_icons::kKeyboardIcon);
    } else if (listed.node->target == config::MenuTarget::kEntry) {
      const config::CommandEntry* entry = CommandFileEntries::Get().Find(listed.node->command);
      auto* active = browser_->GetTabStripModel()->GetActiveTab();
      const std::optional<CommandEntryMatch> match =
          entry ? CommandEntryListRow(*entry, active ? PageURL(active) : GURL(), CommandFileEntries::Get().entries(), EntryMatchOptions(browser_.get())) : std::nullopt;
      if (!match) continue;
      row.kind = RowKind::kAction;
      row.command = kUserCommandAction;
      row.user_id = match->id;
      row.runnable = match->runnable;
      row.title = listed.title;
      // An entry that cannot run now says why after the name menus.toml gave it.
      if (!match->waits.empty()) row.title += u": " + base::UTF8ToUTF16(match->waits);
      row.detail = EntryDetail(entry);
      row.hint = EntryKeyText(entry->id);
      row.icon = Icon(match->is_template ? vector_icons::kSearchIcon : kOpenInNewIcon);
    } else {
      const std::optional<RegisteredTarget> target = RegisteredTargetOf(listed.node->command);
      if (!target) continue;
      // An action of the built-in table keeps its icon and its name that says what it will do; any other command is a command.
      const auto spec = std::ranges::find_if(Actions(), [&target](const ActionSpec& item) { return item.command == target->command && item.left == target->left; });
      row.kind = RowKind::kAction;
      row.command = target->command;
      row.left = target->left;
      row.title = listed.title;
      if (spec != Actions().end() && spec->command == kToggleSiteBlockingCommand && listed.node->title.empty() && !MenuOverride(&menus, listed.node->command)) {
        row.title = SiteBlockingCommandName(browser);
      }
      if (spec != Actions().end() && spec->command == kToggleSuperBoostCommand && listed.node->title.empty() && !MenuOverride(&menus, listed.node->command)) {
        row.title = SuperBoostCommandName(browser);
      }
      if (spec != Actions().end() && spec->command == kZapSuperBoostCommand && IsSuperBoostZapping(browser) && listed.node->title.empty() &&
          !MenuOverride(&menus, listed.node->command)) {
        row.title = u"Stop Zapping";
      }
      if (spec != Actions().end() && spec->command == kRecordPageCommand && listed.node->title.empty() && !MenuOverride(&menus, listed.node->command)) {
        row.title = RecordPageCommandName();
      }
      row.detail = spec != Actions().end() ? u"Action" : u"Command";
      row.hint = ShortcutText(browser, target->command, target->left);
      row.icon = spec != Actions().end() ? Icon(*spec->icon) : Icon(vector_icons::kKeyboardIcon);
    }
    if (row.kind == RowKind::kAction) {
      row.menu_node = listed.node->id;
      // It came from another computer, and starts a program here: the row says so, and does nothing.
      if (!MenuFileEntries::Get().MayRun(row.menu_node)) {
        row.runnable = false;
        row.title = listed.title + u": " + kMenuRowHeldText;
      }
    }
    rows->push_back(std::move(row));
    found->push_back(listed.score);
    ++added;
  }
  return added;
}

std::vector<Row> CommandBar::MenuRows(std::u16string_view query, std::vector<int>* scores) const {
  std::vector<Row> rows;
  std::vector<int> found;
  AppendMenuRows(menu_path_.current(), query, &rows, &found);
  // Typing filters the group and does not re-order it: the rows stay in the order of the menu, then of the file.
  if (rows.empty() && query.empty()) {
    Row note;
    note.kind = RowKind::kAction;
    note.command = kMenuNoteAction;
    note.runnable = false;
    note.title = kMenuEmptyNote;
    note.detail = u"Menu";
    note.icon = Icon(vector_icons::kSearchIcon);
    rows.push_back(std::move(note));
    found.push_back(0);
  }
  if (scores) scores->insert(scores->end(), found.begin(), found.end());
  return rows;
}

// The commands of the boosts whose script runs on the page in front: found by their title or their boost's name; all of them for @actions with nothing typed. A
// private or guest window has no SuperBoost service, and so none.
void CommandBar::AppendBoostCommandRows(std::u16string_view query, std::vector<Row>* rows, std::vector<int>* found) const {
  if (query.empty() && scope_ != BarScope::kActions) return;
  auto* active = browser_->GetTabStripModel()->GetActiveTab();
  SuperBoostService* service = active ? SuperBoostService::Get(browser_->GetProfile()) : nullptr;
  if (!service) return;
  for (const SuperBoostCommandRow& command : service->CommandsFor(active->GetContents())) {
    const std::u16string title = base::UTF8ToUTF16(command.title);
    const std::u16string boost = base::UTF8ToUTF16(command.boost_name);
    const int score = query.empty() ? 0 : MenuNodeScore(query, nullptr, title, {boost});
    if (!query.empty() && !score) continue;
    Row row;
    row.kind = RowKind::kAction;
    row.command = kBoostCommandAction;
    row.title = title;
    row.detail = boost;
    row.user_id = command.id;
    row.hint = EntryKeyText(command.id);
    row.icon = Icon(vector_icons::kKeyboardIcon);
    rows->push_back(std::move(row));
    found->push_back(score);
  }
}

// commands.jsonc: one row for each entry the typed text finds (all of them for @actions with nothing typed). A template with text after its alias leads; one
// without text says what to type and runs nothing. Not in a split pane's bar, which has no place for a new tab. What is offered is decided in
// crescent/command_file_entries.h (CommandBarEntryRows), which the smoke tests.
void CommandBar::AppendUserCommandRows(std::u16string_view query, std::vector<Row>* rows, std::vector<int>* found) const {
  const auto& entries = CommandFileEntries::Get().entries();
  if (entries.empty()) return;
  auto* active = browser_->GetTabStripModel()->GetActiveTab();
  const CommandBarEntryContext context{.pane = mode_ == Mode::kSplitPane || mode_ == Mode::kNeighbourPane,
                                       .off_the_record = browser_->GetProfile()->IsOffTheRecord(),
                                       .actions_scope = scope_ == BarScope::kActions,
                                       .provider_rows = ShowsProviderRows()};
  // The entry the key was bound to (while the first word typed is still its word) comes back with the highest score (kCommandBarBoundEntryScore), so the cut of ActionRows
  // keeps it and the merge in AppendTypedRows puts it first.
  const std::string bound = CommandEntryBoundTo(bound_entry_id_, bound_entry_word_, user_text_);
  for (CommandEntryMatch& match : CommandBarEntryRows(entries, context, query.empty() ? std::u16string() : user_text_, active ? PageURL(active) : GURL(), &MenuFileEntries::Get().resolved(), bound,
                                                      EntryMatchOptions(browser_.get()).wait_text)) {
    Row row;
    row.kind = RowKind::kAction;
    row.command = kUserCommandAction;
    const config::CommandEntry* entry = CommandFileEntries::Get().Find(match.id);
    row.detail = EntryDetail(entry);
    row.hint = EntryKeyText(match.id);
    row.user_id = std::move(match.id);
    row.user_text = std::move(match.text);
    row.runnable = match.runnable;
    row.leads = match.leads;
    row.title = std::move(match.title);
    row.icon = Icon(match.is_template ? vector_icons::kSearchIcon : kOpenInNewIcon);
    rows->push_back(std::move(row));
    found->push_back(match.score);
  }
}

std::vector<Row> CommandBar::PlaceRows(std::u16string_view query, size_t limit,
                                       std::vector<int>* scores) const {
  std::vector<Row> rows;
  std::vector<int> found;
  auto* browser = browser_.get();
  const auto* spaces = SpaceRecords(browser);
  // In @spaces, nothing typed lists them all.
  const bool all = query.empty() && scope_ == BarScope::kSpaces;
  if ((query.empty() && !all) || !spaces ||
      !(mode_ == Mode::kNewTab || mode_ == Mode::kCurrentURL)) {
    return rows;
  }
  const std::string active = ActiveSpace(browser);
  std::map<std::string, std::u16string> space_names;
  size_t listed = 0;  // the Spaces that are not drafts: names show, and Switch to Space is offered, only with more than one
  for (const auto& value : *spaces) {
    const auto* record = value.GetIfDict();
    if (record && SpaceListedInRow(record->FindBool(kSpaceDraftKey).value_or(false))) ++listed;
  }
  for (const auto& value : *spaces) {
    const auto* record = value.GetIfDict();
    const auto* id = record ? record->FindString("id") : nullptr;
    const auto* name = record ? record->FindString("name") : nullptr;
    if (!id || !name) continue;
    const std::u16string title = base::UTF8ToUTF16(*name);
    space_names[*id] = title;
    // A Space still being made (the Create a Space panel is open) is no place to switch to.
    if (!SpaceListedInRow(record->FindBool(kSpaceDraftKey).value_or(false))) continue;
    if (listed < 2 || *id == active) continue;
    const int score = all ? 1 : CommandBarPlaceScore(query, title);
    if (!score) continue;
    Row row;
    row.kind = RowKind::kSpace;
    row.space_id = *id;
    row.title = title;
    row.detail = u"Space";
    row.hint = u"Switch to Space";
    row.icon = Icon(kTabGroupOldIcon);
    rows.push_back(std::move(row));
    found.push_back(score);
  }
  // Folders, in every Space. Choosing one opens its Space and expands it.
  auto* profile = browser->GetProfile();
  auto* prefs = profile->GetPrefs();
  const auto& folders = prefs->GetDict(kSidebarFoldersPref);
  if (!profile->IsOffTheRecord() && HasWritableSidebarFolders(prefs) &&
      IsValidSidebarFolders(folders, prefs->GetDict(kWorkspaceRegistryPref))) {
    const auto index = IndexSidebarFolders(folders);
    for (const auto& [id, record] : index) {
      const auto* name = record->FindString("name");
      const auto* space = record->FindString("space_id");
      if (!name || !space || !space_names.contains(*space)) continue;
      const std::u16string title = base::UTF8ToUTF16(*name);
      const int score = all ? 1 : CommandBarPlaceScore(query, title);
      if (!score) continue;
      Row row;
      row.kind = RowKind::kFolder;
      row.space_id = *space;
      row.folder_id = id;
      row.title = title;
      const std::u16string path = SidebarFolderPath(index, id);
      row.detail = Joined(u"Folder", spaces->size() > 1 ? space_names[*space] : std::u16string());
      if (path.size() > title.size()) row.detail = Joined(row.detail, path);
      row.hint = u"Show";
      row.icon = Icon(vector_icons::kFolderFlippableIcon);
      rows.push_back(std::move(row));
      found.push_back(score);
    }
  }
  const std::optional<size_t> kept = KeptIn(rows);
  return BestRows(std::move(rows), std::move(found), limit, scores, kept);
}

void CommandBar::AppendZeroStateRows(std::vector<Row>* rows) {
  auto* model = browser_->GetTabStripModel();
  // 1. Recent and open tabs, most recently active first.
  std::vector<tabs::TabInterface*> recent;
  for (auto* tab : *model) {
    if (!tab->IsPinned() && !IsExcluded(tab) && !IsUntouchedNewTab(tab)) recent.push_back(tab);
  }
  CollapseSplitPages(&recent);  // a split view is one entry
  std::stable_sort(recent.begin(), recent.end(), [](auto* a, auto* b) {
    return a->GetContents()->GetLastActiveTime() > b->GetContents()->GetLastActiveTime();
  });
  for (size_t i = 0; i < recent.size() && i < 4; ++i) rows->push_back(TabRow(recent[i], true));
  // 2. Zero-suggest (recent searches / on-focus suggestions), at most two.
  size_t suggestions = 0;
  auto* service = TemplateURLServiceFactory::GetForProfile(browser_->GetProfile());
  for (const auto& match : autocomplete_->result()) {
    if (suggestions >= 2 && keep_.empty()) break;
    if (!IsPresentable(match, service) || !CommandBarOffersAddress(user_text_, match.destination_url)) continue;
    if (mode_ == Mode::kCurrentURL && targets_.target &&
        SameURL(match.destination_url, PageURL(targets_.target.get())))
      continue;
    // A page of a split view is offered as that split view (its entry above), not also as a page to open beside it.
    bool split_page = false;
    for (auto* tab : *model) {
      if (tab->IsSplit() && !IsExcluded(tab) &&
          (SameURL(match.destination_url, PageURL(tab)) || SameURL(match.destination_url, tab->GetContents()->GetLastCommittedURL()))) {
        split_page = true;
        break;
      }
    }
    if (split_page) continue;
    Row row = MatchRow(match);
    if (suggestions >= 2 && IdentityOf(row) != keep_) continue;
    rows->push_back(std::move(row));
    ++suggestions;
  }
  // 3. Pinned pages: the active Space first, then other Spaces.
  std::vector<tabs::TabInterface*> pins;
  for (auto* tab : *model) {
    if (tab->IsPinned() && !IsExcluded(tab)) pins.push_back(tab);
  }
  CollapseSplitPages(&pins);
  std::stable_partition(pins.begin(), pins.end(), [&](auto* tab) {
    return IsTabInActiveSpace(browser_.get(), tab);
  });
  for (size_t i = 0; i < pins.size() && i < 3; ++i) rows->push_back(TabRow(pins[i], true));
  // 4. One or two actions (not over a fresh pane or a blank window).
  if (mode_ == Mode::kNewTab || mode_ == Mode::kCurrentURL) {
    for (auto& row : ActionRows({}, 2, nullptr)) rows->push_back(std::move(row));
  }
  std::vector<size_t> order(rows->size());
  std::iota(order.begin(), order.end(), size_t{0});
  std::vector<Row> cut;
  for (size_t index : BarOrderKeeping(std::move(order), max_rows_, KeptIn(*rows))) cut.push_back(std::move((*rows)[index]));
  *rows = std::move(cut);
}

void CommandBar::AppendTypedRows(std::vector<Row>* rows) {
  const auto query = CommandBarFold(user_text_);
  // Crescent's own scopes: only their rows.
  if (scope_ == BarScope::kSpaces || scope_ == BarScope::kActions || scope_ == BarScope::kMenu) {
    std::vector<int> found;
    auto scoped = scope_ == BarScope::kSpaces ? PlaceRows(query, max_rows_, &found)
                  : scope_ == BarScope::kMenu ? MenuRows(query, &found)
                                              : ActionRows(query, max_rows_, &found);
    for (auto& row : scoped) rows->push_back(std::move(row));
    return;
  }
  const bool scoped = scope_ != BarScope::kNone;
  auto* model = browser_->GetTabStripModel();
  std::vector<Row> candidates;
  std::vector<int> scores;
  // The sites that what was typed is the beginning of: how many pages of each the person has, and one of them (a secure one if there is one).
  std::map<std::string, int> site_pages;
  std::map<std::string, GURL> site_page;
  const auto note_site = [&](const GURL& url) {
    const std::string site = scoped ? std::string() : CommandBarSite(query, url);
    if (site.empty()) return site;
    ++site_pages[site];
    GURL& page = site_page[site];
    if (!page.is_valid() || (url.SchemeIs("https") && !page.SchemeIs("https"))) page = url;
    return site;
  };
  std::map<const tabs::TabInterface*, size_t> by_tab;
  auto add_tab = [&](tabs::TabInterface* tab, int score) {
    // Either page of a split view is that split view: one result, scored by its best page.
    tab = SplitRepresentative(tab);
    if (const auto it = by_tab.find(tab); it != by_tab.end()) {
      scores[it->second] = std::max(scores[it->second], score);
      return;
    }
    by_tab[tab] = candidates.size();
    candidates.push_back(TabRow(tab, false));
    scores.push_back(score);
  };
  // Pins (saved URL, so stashed/discarded pins match) and this window's open
  // tabs, including tabs in other Spaces (in a scope, only in @tabs).
  // A split view is one result, found by either page's title or address (crescent/split_row_policy.h).
  std::vector<tabs::TabInterface*> open_tabs;
  std::vector<BarTabCandidate> open_found;
  std::map<std::string, int> split_keys;
  for (auto* tab : *model) {
    if (scoped && scope_ != BarScope::kTabs) break;
    const auto title = TabTitle(tab);
    int score = CommandBarPageScore(query, title, PageURL(tab));
    if (tab->IsPinned())
      score = std::max(score, CommandBarPageScore(query, title, tab->GetContents()->GetLastCommittedURL()));
    else
      score -= 50;  // Pins win ties with ordinary open tabs.
    int split = -1;
    if (const auto id = tab->GetSplit())
      split = split_keys.try_emplace(id->ToString(), static_cast<int>(split_keys.size())).first->second;
    open_found.push_back({.tab = static_cast<int>(open_tabs.size()), .split = split, .score = score, .excluded = IsExcluded(tab)});
    open_tabs.push_back(tab);
  }
  for (const BarTabCandidate& hit : GroupBarTabs(open_found)) {
    // An unloaded copy of a pin that's open in another window
    // (crescent/window_pins.h) is listed as that page.
    if (hit.score > 0) {
      auto* tab = open_tabs[static_cast<size_t>(hit.tab)];
      auto* twin = LoadedTwinElsewhere(browser_.get(), tab);
      add_tab(twin ? twin : tab, hit.score);
    }
  }
  // A saved split view whose pins are not made yet (its folder was never opened, so the pages are only in the import) is a split view too: found by
  // either page's title or address, and choosing it makes its pins, joins them and opens it.
  std::vector<std::string> pending_split_urls;  // the pages of the split views offered above: autocomplete does not offer them a second time as pages to open
  if (!scoped && (mode_ == Mode::kNewTab || mode_ == Mode::kCurrentURL)) {
    const auto* spaces = SpaceRecords(browser_.get());
    for (const PendingSplit& split : PendingImportedSplits(browser_->GetProfile())) {
      int score = 0;
      for (size_t i = 0; i < split.titles.size(); ++i) score = std::max(score, CommandBarPageScore(query, split.titles[i], GURL(split.urls[i])));
      if (score <= 0) continue;
      Row row;
      row.kind = RowKind::kPendingSplit;
      row.folder_id = split.id;
      row.space_id = split.space;
      row.split_titles = split.titles;
      row.title = JoinSplitTitles(split.titles);
      row.hint = kSwitchToSplitHint;
      for (size_t i = 0; i < split.titles.size(); ++i) {
        row.split_icons.push_back(Icon(kKeepIcon));
        row.split_favicon_urls.push_back(GURL(split.urls[i]));
      }
      if (spaces && spaces->size() > 1)
        if (const auto* record = SpaceRecord(browser_.get(), split.space))
          if (const auto* name = record->FindString("name")) row.detail = base::UTF8ToUTF16(*name);
      candidates.push_back(std::move(row));
      scores.push_back(score);
      pending_split_urls.insert(pending_split_urls.end(), split.urls.begin(), split.urls.end());
    }
  }
  // Autocomplete matches. A match for a page open in this window becomes
  // "Switch to Tab" for that tab instead of a duplicate "Open" row.
  auto* service = TemplateURLServiceFactory::GetForProfile(browser_->GetProfile());
  bool first = true;
  std::optional<size_t> search;  // the row that searches for what was typed
  auto scope_row = [](const KeywordChoice& choice) {
    Row row;
    row.kind = RowKind::kScope;
    row.keyword = choice.keyword;
    row.title = choice.keyword;
    row.detail = choice.label;
    row.hint = u"Tab";
    row.icon = Icon(vector_icons::kSearchIcon);
    return row;
  };
  for (const auto& match : autocomplete_->result()) {
    if (!IsPresentable(match, service)) continue;
    if (!scoped && !CommandBarOffersAddress(user_text_, match.destination_url)) continue;
    // "gh crescent" is the entry whose alias is gh, not a search with an engine that has the keyword gh.
    if (!scoped && match.type == AutocompleteMatch::Type::kSearchOtherEngine && CommandEntriesHaveAlias(CommandFileEntries::Get().entries(), match.keyword, &MenuFileEntries::Get().resolved())) continue;
    // In a scope, only its own results (providers mark them from_keyword),
    // not the default engine's suggestions.
    if (scoped && !match.from_keyword) continue;
    // "@tabs Search tabs" enters that scope rather than opening a page.
    if (match.type == AutocompleteMatch::Type::kStarterPack) {
      if (const auto choice = scoped ? std::nullopt : KeywordFor(match.keyword)) {
        candidates.push_back(scope_row(*choice));
        scores.push_back(match.relevance);
      }
      continue;
    }
    // The search for what was typed keeps its own row, whatever kind it comes as (a search made before comes as history) and also when its results are open in a tab.
    if (!scoped && AutocompleteMatch::IsSearchType(match.type) && match.type != AutocompleteMatch::Type::kSearchOtherEngine && !match.from_keyword && CommandBarFold(match.contents) == query) {
      if (search) continue;  // the same search again ("YouTube, video sharing company")
      search = candidates.size();
      candidates.push_back(MatchRow(match));
      scores.push_back(match.relevance);
      first = false;
      continue;
    }
    int score = match.relevance;
    if (first && !AutocompleteMatch::IsSearchType(match.type) &&
        input_.type() == metrics::OmniboxInputType::URL) {
      score = std::max(score, kCommandBarNameStartScore + 50);  // Typed URLs lead.
    }
    first = false;
    tabs::TabInterface* open = nullptr;
    const bool pane_mode = mode_ == Mode::kSplitPane || mode_ == Mode::kNeighbourPane;
    for (auto* tab : *model) {
      if (pane_mode) break;
      if (!IsExcluded(tab) &&
          (SameURL(match.destination_url, PageURL(tab)) ||
           SameURL(match.destination_url, tab->GetContents()->GetLastCommittedURL()))) {
        open = tab;
        break;
      }
    }
    // An open tab in another window of the Profile (@tabs): switch to it
    // there rather than opening the page again.
    if (!open && !pane_mode && match.type == AutocompleteMatch::Type::kOpenTab) {
      auto* profile = browser_->GetProfile();
      ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
        if (window == browser_.get() || window->GetProfile() != profile || window->IsDeleteScheduled())
          return true;
        for (auto* tab : *window->GetTabStripModel()) {
          if (SameURL(match.destination_url, PageURL(tab)) ||
              SameURL(match.destination_url, tab->GetContents()->GetLastCommittedURL())) {
            open = tab;
            return false;
          }
        }
        return true;
      });
      if (!open) continue;  // closed since the provider looked
    }
    if (open) {
      auto* twin = LoadedTwinElsewhere(browser_.get(), open);
      add_tab(twin ? twin : open, std::min(score, kCommandBarNameStartScore));
      continue;
    }
    // A typed address of a page of a split view not made yet gives that split view (above), not also a plain row that would open the page alone.
    if (std::ranges::any_of(pending_split_urls, [&](const std::string& url) { return SameURL(match.destination_url, GURL(url)); })) continue;
    if (IsOwnPage(match)) note_site(match.destination_url);
    candidates.push_back(MatchRow(match));
    // A provider's relevance has no upper bound (a search suggestion may say INT_MAX): one below the bound entry's, so the entry a key was bound to keeps the lead.
    scores.push_back(std::min(score, kCommandBarBoundEntryScore - 1));
  }
  // Chromium leaves the search out now and then (its suggestions may rank it away): the bar always has one.
  if (!scoped && !search && !query.empty() && !user_text_.starts_with(u"@")) {
    if (const auto match = TypedSearch(service)) {
      search = candidates.size();
      candidates.push_back(MatchRow(*match));
      scores.push_back(match->relevance);
    }
  }
  // The site whose name was typed has a row of its own, and its other pages do not fill the list (command_bar_rank.h).
  if (!scoped) {
    std::vector<std::string> pages(candidates.size());
    for (size_t i = 0; i < candidates.size(); ++i) {
      const Row& row = candidates[i];
      // A split view is a page of the site when either of its pages is.
      std::vector<GURL> urls = row.split_favicon_urls;
      if ((row.kind == RowKind::kPin || row.kind == RowKind::kTab) && row.tab) {
        if (row.tab->IsSplit()) for (auto* page : SplitPages(row.tab.get())) urls.push_back(PageURL(page));
        else urls.push_back(PageURL(row.tab.get()));
      }
      for (const GURL& url : urls)
        if (pages[i].empty()) pages[i] = note_site(url);
    }
    const auto [site, score] = CommandBarBestSite(query, site_pages);
    if (!site.empty()) {
      bool listed = false;
      for (size_t i = 0; i < candidates.size(); ++i) {
        const Row& row = candidates[i];
        const bool page = (row.kind == RowKind::kPin || row.kind == RowKind::kTab) && row.tab && !row.tab->IsSplit();
        if (!page && (row.kind != RowKind::kMatch || AutocompleteMatch::IsSearchType(row.match.type))) continue;
        if (!CommandBarIsSitePage(page ? PageURL(row.tab.get()) : row.match.destination_url, site)) continue;
        scores[i] = std::max(scores[i], score);
        pages[i].clear();
        listed = true;
      }
      if (!listed) {
        candidates.push_back(MatchRow(SiteMatch(site_page[site], site)));
        scores.push_back(score);
        pages.emplace_back();
      }
    }
    CommandBarThinSites(&scores, pages);
  }
  // Crescent's own @ scopes, offered as "@" is typed.
  if (!scoped && user_text_.starts_with(u"@"))
    for (const auto keyword : {kSpacesScope, kActionsScope})
      if (keyword.starts_with(base::ToLowerASCII(user_text_)))
        if (const auto choice = KeywordFor(keyword)) {
          candidates.push_back(scope_row(*choice));
          scores.push_back(kCommandBarNameStartScore);
        }
  // Actions only when the typed text matches them. The best action and the
  // best Space or folder always keep a row (they come first in their lists).
  // The entry a key was bound to has the highest score there is (kCommandBarBoundEntryScore): it is kept by the cut to the best actions and, here, it leads
  // the autocomplete matches and every other row; the rows below it stay in their order.
  std::vector<size_t> reserved;
  if (search) reserved.push_back(*search);
  std::vector<int> action_scores;
  auto actions = scoped ? std::vector<Row>() : ActionRows(query, 3, &action_scores);
  if (!actions.empty()) reserved.push_back(candidates.size());
  for (size_t i = 0; i < actions.size(); ++i) {
    candidates.push_back(std::move(actions[i]));
    scores.push_back(action_scores[i]);
  }
  // Spaces and folders by name.
  std::vector<int> place_scores;
  auto places = scoped ? std::vector<Row>() : PlaceRows(query, 3, &place_scores);
  if (!places.empty()) reserved.push_back(candidates.size());
  for (size_t i = 0; i < places.size(); ++i) {
    candidates.push_back(std::move(places[i]));
    scores.push_back(place_scores[i]);
  }
  // A provider's rows, in its program's order, lead; the bar's own results fill the list below them. So does the row that says why a provider cannot run.
  const std::vector<ProviderBarRow> provided = ShowsProviderRows() ? provider_session_.Rows() : std::vector<ProviderBarRow>();
  for (const ProviderBarRow& found : provided) {
    candidates.push_back(ProviderResultRow(found, provider_session_.entry_id()));
    scores.push_back(found.score);
  }
  std::vector<size_t> leading;
  for (size_t i = 0; i < candidates.size(); ++i) {
    if (candidates[i].leads) leading.push_back(i);
  }
  std::vector<size_t> order = CommandBarMergeOrderLed(std::move(scores), max_rows_, reserved, leading);
  if (search) CommandBarKeepSearchNear(&order, *search, leading.size());
  for (size_t index : BarOrderKeeping(std::move(order), max_rows_, KeptIn(candidates)))
    rows->push_back(std::move(candidates[index]));
}

std::string CommandBar::IdentityOf(const Row& row) const {
  const std::string kind = base::NumberToString(static_cast<int>(row.kind));
  switch (row.kind) {
    case RowKind::kMatch:
      // The words too: an engine that is sent them in the body of the request has one address for all.
      if (AutocompleteMatch::IsSearchType(row.match.type)) {
        return BarRowIdentity({kind, "search", base::UTF16ToUTF8(row.match.keyword),
                               row.match.search_terms_args ? base::UTF16ToUTF8(row.match.search_terms_args->search_terms) : std::string(),
                               BarSearchAddress(row.match.destination_url.possibly_invalid_spec())});
      }
      return BarRowIdentity({kind, "page", row.match.destination_url.possibly_invalid_spec()});
    case RowKind::kTab:
    case RowKind::kPin:
      // A pin that is unloaded or loaded meanwhile is the same page.
      return BarRowIdentity({"tab", row.tab ? base::NumberToString(row.tab->GetHandle().raw_value()) : std::string()});
    case RowKind::kSpace:
    case RowKind::kFolder:
    case RowKind::kPendingSplit:
      return BarRowIdentity({kind, row.space_id, row.folder_id});
    case RowKind::kScope:
      return BarRowIdentity({kind, base::UTF16ToUTF8(row.keyword), row.menu_group});
    case RowKind::kAction:
      break;
  }
  // What the command would do, where its number and id do not say it.
  std::string does;
  if (row.command == kUserCommandAction || row.command == kProviderRowAction) {
    does = EntryRunsNow(browser_.get(), row.user_id);
  } else if (row.command == kModeRowAction) {
    const ConfigService* service = ConfigService::Get();
    does = service && service->active_mode_id() == row.user_id ? "off" : "on";
  } else if (row.command == kToggleSiteBlockingCommand) {
    does = base::UTF16ToUTF8(SiteBlockingCommandName(browser_.get()));
  } else if (row.command == kToggleSuperBoostCommand) {
    does = base::UTF16ToUTF8(SuperBoostCommandName(browser_.get()));
  } else if (row.command == kZapSuperBoostCommand) {
    does = IsSuperBoostZapping(browser_.get()) ? "stop" : "start";
  } else if (row.command == kRecordPageCommand) {
    does = base::UTF16ToUTF8(RecordPageCommandName());
  }
  return BarRowIdentity({kind, base::NumberToString(row.command), row.left ? "left" : "", row.user_id, base::UTF16ToUTF8(row.user_text), row.runnable ? "runs" : "",
                         row.provider_value, row.provider_label, does});
}

std::optional<size_t> CommandBar::KeptIn(const std::vector<Row>& rows) const {
  if (keep_.empty()) return std::nullopt;
  for (size_t i = 0; i < rows.size(); ++i) {
    if (IdentityOf(rows[i]) == keep_) return i;
  }
  return std::nullopt;
}

void CommandBar::BuildRows(BarRefresh why) {
  if (!browser_ || !IsNormalWindow(browser_.get())) return;
  const BarSelection before{.index = selected_ < static_cast<int>(rows_.size()) ? selected_ : -1, .chosen = user_moved_, .lost = selection_lost_, .fresh = selection_fresh_};
  std::vector<std::string> shown;
  for (const Row& row : rows_) shown.push_back(row.identity);
  const bool stays = before.index >= 0 && !before.fresh && (before.chosen || why == BarRefresh::kElsewhere);
  keep_ = stays ? rows_[before.index].identity : std::string();
  std::vector<Row> rows;
  if (IsZeroState()) {
    AppendZeroStateRows(&rows);
  } else {
    AppendTypedRows(&rows);
  }
  keep_.clear();
  rows_ = std::move(rows);
  std::vector<std::string> identities;
  for (Row& row : rows_) {
    row.identity = IdentityOf(row);
    identities.push_back(row.identity);
  }
  // Cmd+L with the unchanged URL: Enter keeps meaning "go to this URL".
  const int first = rows_.empty() || (IsZeroState() && !prefill_.empty()) ? -1 : 0;
  const BarSelection after = BarSelectionAfter(why, before, shown, identities, first, deleted_);
  selected_ = after.index;
  user_moved_ = after.chosen;
  selection_lost_ = after.lost;
  selection_fresh_ = after.fresh;
  RebuildRowViews();
}

void CommandBar::RebuildRowViews() {
  favicon_tracker_.TryCancelAll();
  ++generation_;
  field_->GetViewAccessibility().ClearActiveDescendant();
  row_views_.clear();
  list_->RemoveAllChildViews();
  for (size_t i = 0; i < rows_.size(); ++i) {
    auto* view = list_->AddChildView(std::make_unique<CommandBarRowView>(
        rows_[i],
        base::BindRepeating(&CommandBar::OnRowHovered, weak_.GetWeakPtr()),
        base::BindRepeating(&CommandBar::OnRowActivated, weak_.GetWeakPtr())));
    view->GetViewAccessibility().SetPosInSet(static_cast<int>(i) + 1);
    view->GetViewAccessibility().SetSetSize(static_cast<int>(rows_.size()));
    row_views_.push_back(view);
  }
  separator_->SetVisible(!rows_.empty());
  scroll_->SetVisible(!rows_.empty());
  Select(selected_, /*announce=*/false);
  if (selected_ >= 0) {
    // New row views need their bounds before the scroll target is measured.
    widget_->LayoutRootViewIfNecessary();
    row_views_[selected_]->ScrollViewToVisible();
  }
  field_->GetViewAccessibility().SetControlIds({list_->GetViewAccessibility().GetUniqueId()});
  if (rows_.empty())
    field_->GetViewAccessibility().SetIsCollapsed();
  else
    field_->GetViewAccessibility().SetIsExpanded();
  // Favicons for autocomplete URL rows arrive asynchronously.
  auto* favicons = FaviconServiceFactory::GetForProfile(
      browser_->GetProfile(), ServiceAccessType::EXPLICIT_ACCESS);
  if (!favicons) return;
  for (size_t i = 0; i < rows_.size(); ++i) {
    // A split view not made yet: each of its pages' own icon when the profile has one.
    for (size_t pane = 0; pane < rows_[i].split_favicon_urls.size(); ++pane) {
      if (!rows_[i].split_favicon_urls[pane].is_valid()) continue;
      favicons->GetFaviconImageForPageURL(
          rows_[i].split_favicon_urls[pane],
          base::BindOnce(&CommandBar::OnSplitFavicon, weak_.GetWeakPtr(), generation_, i, pane),
          &favicon_tracker_);
    }
    if (rows_[i].kind != RowKind::kMatch || !rows_[i].favicon_url.is_valid()) continue;
    favicons->GetFaviconImageForPageURL(
        rows_[i].favicon_url,
        base::BindOnce(&CommandBar::OnFavicon, weak_.GetWeakPtr(), generation_, i),
        &favicon_tracker_);
  }
}

void CommandBar::OnFavicon(int generation, size_t index,
                           const favicon_base::FaviconImageResult& result) {
  if (generation != generation_ || index >= row_views_.size() || result.image.IsEmpty()) return;
  row_views_[index]->SetIcon(ui::ImageModel::FromImage(result.image));
}

void CommandBar::OnSplitFavicon(int generation, size_t index, size_t pane, const favicon_base::FaviconImageResult& result) {
  if (generation != generation_ || index >= row_views_.size() || result.image.IsEmpty()) return;
  row_views_[index]->SetSplitIcon(pane, ui::ImageModel::FromImage(result.image));
}

void CommandBar::MaybeInlineAutocomplete() {
  const std::u16string shown = std::exchange(inline_, std::u16string());
  std::u16string completion;
  if (!prevent_inline_ && !IsZeroState() && selected_ == 0 && !rows_.empty() &&
      rows_[0].kind == RowKind::kMatch) {
    const auto* match = autocomplete_->result().default_match();
    if (match && match->destination_url == rows_[0].match.destination_url)
      completion = match->inline_autocompletion;
    else if (!rows_[0].match.provider)  // the bar's own row for a site (SiteMatch)
      completion = rows_[0].match.inline_autocompletion;
  }
  if (!shown.empty() && field_->GetText() == user_text_ + shown) {
    if (shown == completion) {
      inline_ = shown;
      return;
    }
    field_->SetText(user_text_);  // An async update replaced the completion.
  }
  if (completion.empty() || field_->GetText() != user_text_ ||
      field_->GetCursorPosition() != user_text_.size()) {
    return;
  }
  inline_ = completion;
  field_->SetText(user_text_ + inline_);
  field_->SetSelectedRange(gfx::Range(user_text_.size(), user_text_.size() + inline_.size()));
}

bool CommandBar::AcceptInline() {
  if (inline_.empty() || field_->GetText() != user_text_ + inline_) return false;
  inline_.clear();
  user_text_ = field_->GetText();
  field_->SetSelectedRange(gfx::Range(user_text_.size()));
  edited_ = true;
  ResetSelection();  // another text now
  UpdateKeywordHint();
  StartQuery(/*prevent_inline=*/true);
  return true;
}

void CommandBar::Select(int index, bool announce) {
  if (index < -1 || index >= static_cast<int>(row_views_.size())) index = -1;
  selected_ = index;
  for (size_t i = 0; i < row_views_.size(); ++i)
    row_views_[i]->SetSelected(static_cast<int>(i) == index);
  UpdateDestinationHints();
  if (index < 0) {
    field_->GetViewAccessibility().ClearActiveDescendant();
    return;
  }
  // Rebuilding rows after each keystroke recreates the views; re-pointing the
  // active descendant then fires a focus event that interrupts typing echo.
  // Only move it when the user moves the selection or the selected row changes.
  const std::u16string key = rows_[index].title + u"\n" + rows_[index].detail;
  if (!announce && key == active_descendant_key_) {
    // Rebind the field to the replacement view without repeating its focus announcement.
    views::ScopedAccessibilityEventBlocker quiet_row(row_views_[index]->GetViewAccessibility());
    field_->GetViewAccessibility().SetActiveDescendant(*row_views_[index]);
    return;
  }
  active_descendant_key_ = key;
  field_->GetViewAccessibility().SetActiveDescendant(*row_views_[index]);
  if (announce)
    row_views_[index]->GetViewAccessibility().NotifyEvent(ax::mojom::Event::kSelection, true);
}

void CommandBar::Move(int delta) {
  const int size = static_cast<int>(row_views_.size());
  if (!size) return;
  int index = selected_ < 0 ? (delta > 0 ? 0 : size - 1) : (selected_ + delta + size) % size;
  ChooseRow(index, /*announce=*/true);
  row_views_[index]->ScrollViewToVisible();
}

void CommandBar::ChooseRow(int index, bool announce) {
  user_moved_ = true;
  selection_lost_ = false;
  selection_fresh_ = false;
  Select(index, announce);
}

int CommandBar::IndexOf(const CommandBarRowView* row) const {
  for (size_t i = 0; i < row_views_.size(); ++i) {
    if (row_views_[i] == row) return static_cast<int>(i);
  }
  return -1;
}

void CommandBar::OnRowHovered(CommandBarRowView* row, const gfx::Point& at) {
  if (!pointer_.Moved(at.x(), at.y())) return;
  const int index = IndexOf(row);
  if (index < 0 || (index == selected_ && user_moved_)) return;
  ChooseRow(index, /*announce=*/false);
}

void CommandBar::OnRowActivated(CommandBarRowView* row) {
  const int index = IndexOf(row);
  if (index < 0) return;
  if (!refresh_pending_) {
    RunRow(index);
    return;
  }
  // The files changed since these rows were made. The refresh deletes this view, which is still in its own event, so it comes first in a task of its own.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&CommandBar::RunRowIfStillThere, weak_.GetWeakPtr(), rows_[index].identity));
}

void CommandBar::RunRowIfStillThere(std::string identity) {
  RefreshNow();
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (rows_[i].identity != identity) continue;
    RunRow(static_cast<int>(i));
    return;
  }
}

void CommandBar::ContentsChanged(views::Textfield*, const std::u16string& new_contents) {
  if (closing_) return;
  const bool pasted = std::exchange(pasting_, false);
  // Deleting (or replacing the inline completion) never re-inlines.
  const bool prevent_inline = new_contents.size() <= user_text_.size();
  // A space typed right after a keyword ("yt ", "@tabs ") enters it, as in
  // Chromium's omnibox: the text before it is exactly the keyword, the caret
  // is at the end, and the space wasn't pasted, composed by an input method
  // or left behind by a deletion ("yt c" and Backspace).
  const bool space_typed = !pasted && field_ && !field_->IsIMEComposing() && new_contents.size() > 1 &&
                           new_contents.size() >= user_text_.size() && IsKeywordSpace(new_contents.back()) &&
                           field_->GetSelectedRange() == gfx::Range(new_contents.size());
  edited_ = true;
  inline_.clear();
  user_text_ = new_contents;
  ResetSelection();
  // Editing the word the key typed is choosing something else: the entry the key was bound to no longer leads.
  if (!bound_entry_id_.empty() && CommandEntryBoundTo(bound_entry_id_, bound_entry_word_, user_text_).empty()) bound_entry_id_.clear();
  if (scope_ == BarScope::kNone && space_typed && KeywordSpaceTriggering()) {
    const std::u16string word = user_text_.substr(0, user_text_.size() - 1);
    if (const auto choice = KeywordFor(word); choice && choice->keyword == word) {
      EnterKeyword(*choice, u"");
      return;
    }
  }
  UpdateKeywordHint();
  StartQuery(prevent_inline);
}

void CommandBar::OnAfterPaste() {
  pasting_ = true;
}

// Chromium's "space after a keyword enters it" setting (on unless turned off).
bool CommandBar::KeywordSpaceTriggering() const {
  const auto* prefs = browser_ ? browser_->GetProfile()->GetPrefs() : nullptr;
  const auto* trigger = prefs ? prefs->FindPreference(omnibox::kKeywordSpaceTriggeringEnabled) : nullptr;
  return !trigger || !trigger->GetValue()->is_bool() || trigger->GetValue()->GetBool();
}

// A word the bar can search with alone: a search engine's keyword (not an
// "ask" engine or an extension's), a non-AI starter-pack scope, or one of
// Crescent's own @ scopes.
std::optional<CommandBar::KeywordChoice> CommandBar::KeywordFor(std::u16string_view word) const {
  if (word.empty() || !browser_) return std::nullopt;
  // Crescent's own scopes, in any case ("@Spaces"); @spaces only where the
  // window has Spaces (not in private windows).
  const std::u16string lower = base::ToLowerASCII(word);
  for (const auto scope : {BarScope::kSpaces, BarScope::kActions}) {
    const std::u16string_view keyword = scope == BarScope::kSpaces ? kSpacesScope : kActionsScope;
    if (lower != keyword) continue;
    if (scope == BarScope::kSpaces && !CanUseSpaces(browser_.get())) return std::nullopt;
    return KeywordChoice{scope, std::u16string(keyword), BarScopeLabel(scope, {}), BarScopePlaceholder(scope, {})};
  }
  // An alias of a group of menus.toml enters the group, as an engine's keyword enters its search; it wins over one with the same text.
  if (const config::MenuNode* group = MenuGroupForAlias(MenuFileEntries::Get().resolved(), word)) {
    const std::u16string title = base::UTF8ToUTF16(group->title);
    return KeywordChoice{BarScope::kMenu, base::UTF8ToUTF16(group->id), BarScopeLabel(BarScope::kMenu, title), BarScopePlaceholder(BarScope::kMenu, title)};
  }
  // An alias of an entry in commands.jsonc wins over a search engine's keyword with the same text: no keyword mode for it, so "gh crescent" is the entry.
  if (CommandEntriesHaveAlias(CommandFileEntries::Get().entries(), word, &MenuFileEntries::Get().resolved())) return std::nullopt;
  auto* service = TemplateURLServiceFactory::GetForProfile(browser_->GetProfile());
  if (!service || !service->loaded()) return std::nullopt;
  // As Chromium's keyword mode: the keyword as the omnibox cleans it ("YT",
  // "www.duckduckgo.com"), an engine it can search with (not an inactive or
  // URL-only one), never an "ask" engine or an extension's.
  const TemplateURL* url = service->GetTemplateURLForKeyword(
      AutocompleteInput::CleanUserInputKeyword(service, std::u16string(word)));
  if (!url || url->is_ask_type() || url->type() == TemplateURL::OMNIBOX_API_EXTENSION ||
      !url->CanBeUsedForKeywordMatching() || !url->SupportsReplacement(service->search_terms_data()))
    return std::nullopt;
  using Id = template_url_starter_pack_data::StarterPackId;
  BarScope scope = BarScope::kEngine;
  switch (url->starter_pack_id()) {
    case Id::kTabs: scope = BarScope::kTabs; break;
    case Id::kHistory:
      if (browser_->GetProfile()->IsOffTheRecord()) return std::nullopt;  // as Chromium
      scope = BarScope::kHistory;
      break;
    case Id::kBookmarks: scope = BarScope::kBookmarks; break;
    default:
      if (url->starter_pack_id() != Id{}) return std::nullopt;  // an AI scope
  }
  return KeywordChoice{scope, url->keyword(), BarScopeLabel(scope, url->short_name()),
                       BarScopePlaceholder(scope, url->short_name())};
}

void CommandBar::EnterKeyword(const KeywordChoice& choice, std::u16string rest) {
  if (!field_ || closing_) return;
  // A group of menus.toml: its id is what the choice carries as its keyword.
  if (choice.scope == BarScope::kMenu) {
    EnterMenuGroup(base::UTF16ToUTF8(choice.keyword), std::move(rest));
    return;
  }
  scope_ = choice.scope;
  keyword_ = choice.keyword;
  pill_->SetText(choice.label);
  pill_->SetVisible(true);
  field_->ShowPlaceholder(choice.placeholder);
  hint_->SetVisible(false);
  user_text_ = std::move(rest);
  edited_ = true;
  inline_.clear();
  field_->SetText(user_text_);
  field_->SetSelectedRange(gfx::Range(user_text_.size()));
  field_->GetViewAccessibility().SetDescription(choice.label + u". Backspace leaves it.");
  field_->GetViewAccessibility().AnnouncePolitely(choice.label);
  if (pill_->parent()) pill_->parent()->InvalidateLayout();
  ResetSelection();
  StartQuery(/*prevent_inline=*/true);
}

void CommandBar::LeaveKeyword(bool restore_keyword) {
  if (scope_ == BarScope::kNone || !field_) return;
  // In a group of menus.toml Backspace goes up one level and Escape leaves the menu.
  if (scope_ == BarScope::kMenu) {
    LeaveMenuGroup(/*all=*/!restore_keyword);
    return;
  }
  if (restore_keyword) user_text_ = user_text_.empty() ? keyword_ : keyword_ + u" " + user_text_;
  scope_ = BarScope::kNone;
  keyword_.clear();
  pill_->SetVisible(false);
  field_->ShowPlaceholder(kPlaceholder);
  inline_.clear();
  field_->SetText(user_text_);
  field_->SetSelectedRange(gfx::Range(user_text_.size()));
  field_->GetViewAccessibility().RemoveDescription();
  if (pill_->parent()) pill_->parent()->InvalidateLayout();
  UpdateKeywordHint();
  ResetSelection();
  StartQuery(/*prevent_inline=*/true);
}

// The pill is the titles of the groups entered ("Work › CI"), then the field's placeholder and the spoken text, all from the file as it is now.
void CommandBar::ShowMenuLabels() {
  const config::MenusResolved& menus = MenuFileEntries::Get().resolved();
  const std::u16string label = menu_path_.Label(menus);
  const std::u16string title = MenuGroupLabel(menus, menu_path_.current());
  pill_->SetText(BarScopeLabel(BarScope::kMenu, label));
  pill_->SetVisible(true);
  field_->ShowPlaceholder(BarScopePlaceholder(BarScope::kMenu, title));
  hint_->SetVisible(false);
  field_->GetViewAccessibility().SetDescription(label + u". Backspace goes up a level.");
  field_->GetViewAccessibility().AnnouncePolitely(label);
  if (pill_->parent()) pill_->parent()->InvalidateLayout();
}

void CommandBar::ResetSelection() {
  user_moved_ = false;
  selection_lost_ = false;
  selection_fresh_ = true;
  deleted_.clear();
  selected_ = -1;
}

void CommandBar::LoseSelection() {
  ResetSelection();
  selection_lost_ = true;
  selection_fresh_ = false;
  Select(-1, /*announce=*/false);
}

// The group is shown like a keyword scope: a pill with its title, the field's placeholder, and the typed text kept as the filter.
void CommandBar::ShowMenuScope(std::u16string rest) {
  ShowMenuLabels();
  user_text_ = std::move(rest);
  edited_ = true;
  inline_.clear();
  field_->SetText(user_text_);
  field_->SetSelectedRange(gfx::Range(user_text_.size()));
  ResetSelection();
  StartQuery(/*prevent_inline=*/true);
}

void CommandBar::EnterMenuGroup(const std::string& group, std::u16string rest) {
  if (!field_ || closing_) return;
  const config::MenuNode* node = MenuFileEntries::Get().resolved().Find(group);
  if (!node || node->kind != config::MenuNodeKind::kGroup) {
    BuildRows(BarRefresh::kElsewhere);  // the file changed and the group has gone: the list shows what is there now
    return;
  }
  // What the bar was in before the first group is given back when the menu is left.
  menu_path_.Enter(group, scope_ == BarScope::kMenu ? BarScope::kNone : scope_, keyword_);
  scope_ = BarScope::kMenu;
  keyword_.clear();
  ShowMenuScope(std::move(rest));
}

void CommandBar::LeaveMenuGroup(bool all) {
  if (scope_ != BarScope::kMenu || !field_) return;
  // Backspace goes up one level; Escape (or the last Backspace) leaves the menu and gives back what the bar was in.
  if (!all && menu_path_.Up()) {
    ShowMenuScope(user_text_);
    return;
  }
  const MenuOrigin origin = menu_path_.Leave();
  scope_ = BarScope::kNone;
  keyword_.clear();
  ResetSelection();
  if (origin.scope == BarScope::kActions) {
    if (const auto choice = KeywordFor(origin.keyword)) {
      EnterKeyword(*choice, user_text_);
      return;
    }
  }
  pill_->SetVisible(false);
  field_->ShowPlaceholder(kPlaceholder);
  inline_.clear();
  field_->SetText(user_text_);
  field_->SetSelectedRange(gfx::Range(user_text_.size()));
  field_->GetViewAccessibility().RemoveDescription();
  if (pill_->parent()) pill_->parent()->InvalidateLayout();
  UpdateKeywordHint();
  StartQuery(/*prevent_inline=*/true);
}

void CommandBar::OnMenusChanged() {
  menus_changed_ = true;
  ScheduleRefresh();
}

void CommandBar::ScheduleRefresh() {
  if (closing_ || refresh_pending_) return;
  refresh_pending_ = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&CommandBar::RefreshNow, weak_.GetWeakPtr()));
}

void CommandBar::RefreshNow() {
  if (!std::exchange(refresh_pending_, false)) return;
  const bool menus_changed = std::exchange(menus_changed_, false);
  if (closing_ || !field_ || !list_) return;
  if (scope_ == BarScope::kMenu && menus_changed) {
    // The group the bar is in may be gone, or its parent: the path ends at the deepest one still in the file. One that is still there may have another title now, which
    // the pill, the placeholder and the spoken text say.
    const bool trimmed = menu_path_.Trim(MenuFileEntries::Get().resolved());
    if (trimmed && menu_path_.empty()) {
      LeaveMenuGroup(/*all=*/true);
      LoseSelection();
      return;
    }
    // The bar is in another group now when the path got shorter (a subgroup that was open has gone), so the row that was selected is no longer the one the person chose.
    // A rename leaves the path as it is, and the selection with it.
    if (trimmed) LoseSelection();
    ShowMenuLabels();
    BuildRows(BarRefresh::kElsewhere);
    return;
  }
  // An alias a group has now, or has lost, changes the hint that says Tab enters it. A provider's alias may have come or gone too: the query that waits for one that has
  // gone is dropped before it starts, and its rows with it.
  if (menus_changed) UpdateKeywordHint();
  UpdateProviderQuery();
  BuildRows(BarRefresh::kElsewhere);
}

void CommandBar::UpdateKeywordHint() {
  if (!hint_) return;
  std::optional<KeywordChoice> choice;
  // Not for the unedited address Cmd+L shows (as Chromium: no keyword for
  // the input on focus).
  if (scope_ == BarScope::kNone && !IsZeroState()) {
    const auto typed = SplitKeywordText(user_text_);
    if (!typed.spaced) choice = KeywordFor(typed.word);
  }
  hint_->SetVisible(choice.has_value());
  if (choice) hint_->SetText(u"Tab: " + choice->label);
  if (hint_->parent()) hint_->parent()->InvalidateLayout();
}

CommandBarDestination CommandBar::Destination() const {
  // Split-pane and blank-window bars already have a fixed destination.
  if (mode_ != Mode::kNewTab && mode_ != Mode::kCurrentURL) return CommandBarDestination::kDefault;
#if BUILDFLAG(IS_MAC)
  constexpr int kAccelerator = ui::EF_COMMAND_DOWN;
  constexpr int kOther = ui::EF_ALT_DOWN | ui::EF_CONTROL_DOWN;
#else
  constexpr int kAccelerator = ui::EF_CONTROL_DOWN;
  constexpr int kOther = ui::EF_ALT_DOWN | ui::EF_COMMAND_DOWN;
#endif
  return CommandBarDestinationFor(modifier_flags_ & kAccelerator,
                                  modifier_flags_ & ui::EF_SHIFT_DOWN,
                                  modifier_flags_ & kOther);
}

void CommandBar::UpdateDestinationHints() {
  const auto hint = CommandBarDestinationHint(Destination());
  for (size_t i = 0; i < row_views_.size() && i < rows_.size(); ++i) {
    const bool entry_row = rows_[i].kind == RowKind::kAction && (rows_[i].command == kUserCommandAction || rows_[i].command == kProviderRowAction);
    const bool navigates = rows_[i].kind == RowKind::kMatch || (entry_row && rows_[i].runnable);
    row_views_[i]->SetHint(
        static_cast<int>(i) == selected_ && navigates && !hint.empty() ? std::u16string(hint)
                                                                        : rows_[i].hint,
        rows_[i].detail);
  }
}

bool CommandBar::HandleKeyEvent(views::Textfield*, const ui::KeyEvent& event) {
  if (closing_) return false;
  pasting_ = false;  // a key, not a paste, makes the next change
  if (event.type() == ui::EventType::kKeyPressed) RefreshNow();  // what the key acts on is the list as it is now
  if (closing_ || !field_) return false;
  // Modifier presses and releases update where Enter will open the page.
  constexpr int kModifiers =
      ui::EF_SHIFT_DOWN | ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN | ui::EF_COMMAND_DOWN;
  if ((event.flags() & kModifiers) != modifier_flags_) {
    modifier_flags_ = event.flags() & kModifiers;
    UpdateDestinationHints();
  }
  if (event.type() != ui::EventType::kKeyPressed) return false;
  const bool control = event.IsControlDown() && !event.IsAltDown() && !event.IsCommandDown();
  switch (event.key_code()) {
    case ui::VKEY_UP:
      Move(-1);
      return true;
    case ui::VKEY_DOWN:
      Move(1);
      return true;
    case ui::VKEY_P:
      if (!control) break;
      Move(-1);
      return true;
    case ui::VKEY_N:
      if (!control) break;
      Move(1);
      return true;
    case ui::VKEY_RETURN:
      if (event.is_repeat()) return true;  // a key held down chooses nothing
      if (selected_ >= 0 && selected_ < static_cast<int>(rows_.size())) {
        RunRow(selected_);
      } else if (selection_lost_) {
        Move(1);  // the row that was selected is gone: this press selects the first one, and the next may run it
      } else {
        RunVerbatim();
      }
      return true;
    case ui::VKEY_ESCAPE:
      if (scope_ != BarScope::kNone) {
        LeaveKeyword(/*restore_keyword=*/false);
        return true;
      }
      Close(false);
      return true;
    case ui::VKEY_BACK:
      if (scope_ != BarScope::kNone && field_->GetSelectedRange() == gfx::Range(0)) {
        LeaveKeyword(/*restore_keyword=*/true);
        return true;
      }
      break;
    case ui::VKEY_DELETE: {
      // Shift+Delete removes the selected suggestion through the provider
      // that made it (history, a learned shortcut, a search suggestion).
      if (!event.IsShiftDown() || selected_ < 0 || selected_ >= static_cast<int>(rows_.size()))
        break;
      const Row& row = rows_[selected_];
      if (row.kind != RowKind::kMatch || !row.match.SupportsDeletion()) break;
      const AutocompleteMatch match = row.match;
      deleted_ = row.identity;  // the next row that is still there is selected when it has gone
      autocomplete_->DeleteMatch(match);
      return true;
    }
    case ui::VKEY_TAB:
      // Tab searches with the keyword typed ("yt", "yt cats"), else accepts
      // the inline completion; it never moves focus.
      if (event.IsShiftDown()) return true;
      if (selected_ >= 0 && selected_ < static_cast<int>(rows_.size()) &&
          rows_[selected_].kind == RowKind::kScope) {
        RunRow(selected_);
        return true;
      }
      if (scope_ == BarScope::kNone && !IsZeroState()) {
        // The typed text, not a shown completion (as Chromium: the keyword
        // wins over inline autocompletion).
        const auto typed = SplitKeywordText(user_text_);
        if (const auto choice = KeywordFor(typed.word)) {
          EnterKeyword(*choice, typed.rest);
          return true;
        }
      }
      AcceptInline();
      return true;
    case ui::VKEY_RIGHT:
    case ui::VKEY_END:
      // Moving the caret to the end also accepts a shown completion.
      return !event.IsShiftDown() && AcceptInline();
    default:
      break;
  }
#if !BUILDFLAG(IS_MAC)
  // macOS routes Cmd+T/Cmd+L through the main menu to the browser window;
  // elsewhere the bubble's own focus manager does not know the shortcuts.
  if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_.get())) {
    const ui::Accelerator pressed(event);
    for (int command : {kCommandBarCommand, kCommandBarCurrentURLCommand}) {
      ui::Accelerator accelerator;
      if (view->GetAccelerator(command, &accelerator) && accelerator == pressed) {
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
            FROM_HERE, base::BindOnce(
                           [](base::WeakPtr<BrowserWindowInterface> window, int command) {
                             if (window && CanRunCommandBarCommand(window.get(), command))
                               RunCommandBarCommand(window.get(), command);
                           },
                           browser_, command));
        return true;
      }
    }
  }
#endif
  return false;
}

void CommandBar::RunRow(int index) {
  // Files changed and the list on screen is from before: nothing of it runs (OnRowActivated waits for the refresh, a key press makes it).
  if (closing_ || refresh_pending_ || index < 0 || index >= static_cast<int>(rows_.size())) return;
  const Row row = rows_[index];
  switch (row.kind) {
    case RowKind::kMatch:
      Navigate(row.match, Destination());
      return;
    case RowKind::kTab:
    case RowKind::kPin:
      SwitchToTab(row.tab);
      return;
    case RowKind::kAction:
      if (row.command == kMenuNoteAction) return;  // "Nothing in this menu yet" is no command
      // A row of menus.toml that came from another computer: what its command does is asked again, of commands.jsonc as it is now.
      if (!row.menu_node.empty() && !MenuFileEntries::Get().MayRun(row.menu_node)) {
        if (row.runnable) BuildRows(BarRefresh::kElsewhere);  // it was listed as one that runs
        return;
      }
      if (row.command == kModPanelAction) {
        RunModPanelRow(row.user_id);
      } else if (row.command == kModeRowAction) {
        RunModeRow(row.user_id);
      } else if (row.command == kBoostCommandAction) {
        auto* active = browser_->GetTabStripModel()->GetActiveTab();
        content::WebContents* page = active ? active->GetContents() : nullptr;
        const std::string id = row.user_id;
        Close(false);
        RunSuperBoostCommand(page, id);
      } else if (row.command == kUserCommandAction || row.command == kProviderRowAction) {
        RunUserCommand(row);
      } else {
        RunAction(row.command, row.left);
      }
      return;
    case RowKind::kSpace:
    case RowKind::kFolder:
      OpenPlace(row.space_id, row.folder_id);
      return;
    case RowKind::kScope:
      if (!row.menu_group.empty()) {
        EnterMenuGroup(row.menu_group, u"");
        return;
      }
      if (const auto choice = KeywordFor(row.keyword)) EnterKeyword(*choice, u"");
      return;
    case RowKind::kPendingSplit:
      OpenPendingSplit(row.folder_id);
      return;
  }
}

void CommandBar::RunVerbatim() {
  std::u16string text;
  base::TrimWhitespace(field_->GetText(), base::TRIM_ALL, &text);
  if (text.empty()) {
    Close(false);
    return;
  }
  // Resolve with this bar's own provider set: a typed (non-zero) pass runs
  // the synchronous providers and yields the verbatim URL/search default.
  edited_ = true;
  user_text_ = text;
  StartQuery(/*prevent_inline=*/true);
  if (closing_) return;
  const auto* match = autocomplete_->result().default_match();
  if (!match || !match->destination_url.is_valid()) {
    Close(false);
    return;
  }
  Navigate(AutocompleteMatch(*match), Destination());
}

void ActivateInItsSpace(base::WeakPtr<BrowserWindowInterface> window,
                        base::WeakPtr<tabs::TabInterface> tab);

bool OpenInSplitView(BrowserWindowInterface* browser, const GURL& url);

void CommandBar::Learn(const AutocompleteMatch& match) {
  Profile* profile = browser_ ? browser_->GetProfile() : nullptr;
  if (!profile || profile->IsOffTheRecord() || IsZeroState() || user_text_.empty()) return;
  if (auto backend = ShortcutsBackendFactory::GetForProfile(profile))
    backend->AddOrUpdateShortcut(user_text_, match);
}

namespace {
// `match`'s search, made with the engine whose keyword is `keyword` instead of the default one: only a plain search of
// the default engine is swapped (a keyword search, such as the YouTube pill, keeps its engine), and only for an engine
// that can search (not an "ask" engine, an extension's or a built-in scope). Invalid when nothing is swapped.
GURL PrivateEngineURL(Profile* profile, const AutocompleteMatch& match, const std::string& keyword) {
  if (keyword.empty() || !match.search_terms_args) return GURL();
  auto* service = TemplateURLServiceFactory::GetForProfile(profile);
  if (!service || !service->loaded()) return GURL();
  const TemplateURL* current = match.GetTemplateURL(service);
  if (current && current != service->GetDefaultSearchProvider()) return GURL();
  const TemplateURL* engine = service->GetTemplateURLForKeyword(base::UTF8ToUTF16(keyword));
  if (!engine || engine->is_ask_type() || engine->type() == TemplateURL::OMNIBOX_API_EXTENSION ||
      engine->starter_pack_id() != template_url_starter_pack_data::StarterPackId{} ||
      !engine->SupportsReplacement(service->search_terms_data()))
    return GURL();
  TemplateURLRef::SearchTermsArgs args(match.search_terms_args->search_terms);
  return GURL(engine->url_ref().ReplaceSearchTerms(args, service->search_terms_data(), nullptr));
}
}  // namespace

void CommandBar::Navigate(const AutocompleteMatch& chosen, CommandBarDestination destination, bool learn) {
  auto window = browser_;
  if (!window || !chosen.destination_url.is_valid()) return;
  // Google searches from the bar open the Web results (no AI Overviews) when
  // the Profile asks for it (crescent/command_bar_scope.h).
  AutocompleteMatch match = chosen;
  if (AutocompleteMatch::IsSearchType(match.type)) {
    PrefService* prefs = window->GetProfile()->GetPrefs();
    // A private window can search with another engine (Settings › Profiles › the Profile’s page › Search).
    if (window->GetProfile()->IsOffTheRecord() && prefs->FindPreference(kPrivateEnginePref)) {
      if (const GURL url = PrivateEngineURL(window->GetProfile(), match, prefs->GetString(kPrivateEnginePref)); url.is_valid())
        match.destination_url = url;
    }
    if (prefs->FindPreference(kHideAiOverviewsPref) && prefs->GetBoolean(kHideAiOverviewsPref))
      match.destination_url = WithoutAiOverviews(match.destination_url);
    if (prefs->FindPreference(kHideAiOtherEnginesPref) && prefs->GetBoolean(kHideAiOtherEnginesPref))
      match.destination_url = WithoutOtherEnginesAi(match.destination_url);
    if (prefs->FindPreference(kSafeSearchPref) && prefs->GetBoolean(kSafeSearchPref))
      match.destination_url = WithSafeSearch(match.destination_url);
  }
  auto* browser = window.get();
  if (learn) Learn(match);
  if (destination == CommandBarDestination::kSplitView) {
    Close(/*committed=*/true);
    if (window && OpenInSplitView(window.get(), match.destination_url)) return;
    if (!window) return;
    destination = CommandBarDestination::kNewTab;
  }
  base::WeakPtr<tabs::TabInterface> target;
  if (CommandBarOpenPlaceFor(destination, NavigatesTarget(), IsInWindow(browser, targets_.target.get())) == CommandBarOpenPlace::kTargetTab)
    target = targets_.target;
  // Cmd+T over a Space's empty state: the page opens there, as Arc has no blank tab to leave behind.
  if (!target && mode_ == Mode::kNewTab && destination == CommandBarDestination::kDefault)
    if (auto* active = browser->GetTabStripModel()->GetActiveTab(); IsSpaceFiller(active))
      target = active->GetWeakPtr();
  const bool typed_url = match.type == AutocompleteMatch::Type::kUrlWhatYouTyped;
  NavigateParams params(browser, match.destination_url,
                        ui::PageTransitionFromInt(match.transition |
                                                  ui::PAGE_TRANSITION_FROM_ADDRESS_BAR));
  params.disposition = target ? WindowOpenDisposition::kCurrentTab
                       : destination == CommandBarDestination::kBackgroundTab
                           ? WindowOpenDisposition::kNewBackgroundTab
                           : WindowOpenDisposition::kNewForegroundTab;
  params.tabstrip_add_types = AddTabTypes::ADD_ACTIVE;
  if (target) params.source_contents = target->GetContents();
  // A Space's empty state is no page to go Back to: the page takes its place in history.
  if (target && IsSpaceFiller(target.get())) {
    auto* entry = target->GetContents()->GetController().GetLastCommittedEntry();
    // The history observer removes a generated blank after a new page commits.
    // Preserve explicit replacement for lone fillers without a creation mark.
    params.should_replace_current_entry = !entry || !HasLastTabBlankMark(*entry);
  }
  params.is_using_https_as_default_scheme = typed_url && input_.added_default_scheme_to_typed_url();
  params.url_typed_with_http_scheme = typed_url && input_.typed_url_had_http_scheme();
  params.input_start = base::TimeTicks::Now();
  Close(/*committed=*/true);
  ::Navigate(&params);
  if (!window) return;
  // The pane navigated by Enter becomes the focused pane.
  if (target && IsInWindow(window.get(), target.get())) {
    ActivateInItsSpace(window, target);
    if (target) target->GetContents()->Focus();
  }
}

void CommandBar::SwitchToTab(base::WeakPtr<tabs::TabInterface> tab) {
  // An unloaded copy of a pin that's open in another window
  // (crescent/window_pins.h), from any row: that page, rather than a second
  // one loading.
  if (tab && tab->GetBrowserWindowInterface())
    if (auto* twin = LoadedTwinElsewhere(tab->GetBrowserWindowInterface(), tab.get())) tab = twin->GetWeakPtr();
  // A blank window's untouched Start Page is closed once the switch is made,
  // as Chromium closes an orphaned New Tab page it switches away from.
  base::WeakPtr<tabs::TabInterface> orphan;
  if (mode_ == Mode::kBlankWindow && targets_.target && targets_.target.get() != tab.get())
    orphan = targets_.target;
  // Dismissal semantics: an untouched blank split pane is discarded first.
  Close(/*committed=*/false);
  if (!tab || !tab->GetBrowserWindowInterface()) return;
  auto window = tab->GetBrowserWindowInterface()->GetWeakPtr();
  // Favorites belong to every Space: switching to one keeps the current Space.
  if (CanUseSpaces(window.get()) && !IsTabInActiveSpace(window.get(), tab.get()))
    SwitchSpace(window.get(), SpaceForTab(window.get(), tab.get()));
  // Space switches activate tabs and run observers; revalidate everything.
  if (!window || !tab || !IsInWindow(window.get(), tab.get())) return;
  // A split view that is closed (its pages unloaded) opens whole.
  for (auto* page : SplitPages(tab.get())) LoadStashed(page->GetContents());
  if (!window || !tab || !IsInWindow(window.get(), tab.get())) return;
  auto* model = window->GetTabStripModel();
  model->ActivateTabAt(model->GetIndexOfTab(tab.get()));
  // A tab in another window (@tabs): bring that window forward too.
  if (window && window.get() != browser_.get() && window->GetWindow()) window->GetWindow()->Activate();
  if (window) RefreshSpaces(window.get());
  if (orphan && !orphan->IsSplit() && IsUntouchedNewTab(orphan.get())) {
    auto* home = orphan->GetBrowserWindowInterface();
    auto* home_model = home ? home->GetTabStripModel() : nullptr;
    if (home_model && !home_model->closing_all()) {
      // A window filled with copies of the Profile's pins that holds nothing
      // else, every one also in another window (crescent/window_pins.h),
      // closes whole: closing just the Start Page would load one of them.
      const int index = home_model->GetIndexOfTab(orphan.get());
      if (HoldsOnlyPinCopies(home, orphan.get())) {
        CloseCopiesWindow(home);
      } else if (index != TabStripModel::kNoTab) {
        // CLOSE_NONE: an untouched Start Page is not Archive/recently-closed history.
        home_model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
      }
    }
  }
}

void CommandBar::RunAction(int command, bool left) {
  auto window = browser_;
  Close(/*committed=*/false);
  // Run after the bar's widget has gone so dialogs anchor to the window.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<BrowserWindowInterface> window, int command, bool left) {
                       if (!window || !IsNormalWindow(window.get())) return;
                       if (command == kSplitRightCommandBarCommand) {
                         OpenSplitPane(window.get(), left);
                       } else if (command == kWelcomeAction) {
                         ShowCrescentWelcome(window.get());
                       } else if (command == kGuideAction) {
                         ShowCrescentGuide(window.get());
                       } else if (command == kModeOffAction) {
                         SwitchModeInWindow(window.get(), config::kModeOff);
                       } else if (command == kModeShowAction) {
                         ShowModesInCommandBar(window.get());
                       } else if (chrome::IsCommandEnabled(window.get(), command)) {
                         chrome::ExecuteCommand(window.get(), command);
                       }
                     },
                     window, command, left));
}

void CommandBar::OnModesChanged() {
  const ConfigService* service = ConfigService::Get();
  if (!service) return;
  std::string now = ModesShown(*service);
  if (now == modes_shown_) return;
  modes_shown_ = std::move(now);
  OnCommandEntriesChanged();
}

// A mode's row: on, or off when it is on. `id` is a copy, as for a mod's panel.
void CommandBar::RunModeRow(std::string id) {
  auto window = browser_;
  Close(/*committed=*/false);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<BrowserWindowInterface> window, std::string id) {
                       if (window && IsNormalWindow(window.get())) ToggleMode(window.get(), id);
                     },
                     window, std::move(id)));
}

void RunModCommand(BrowserWindowInterface* browser, const std::string& id);

// The command of a mod's panel or page: the bar closes first, as for an action. `id` is a copy: closing may take the row with it.
void CommandBar::RunModPanelRow(std::string id) {
  auto window = browser_;
  Close(/*committed=*/false);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<BrowserWindowInterface> window, const std::string& id) {
                       if (window && IsNormalWindow(window.get())) RunModCommand(window.get(), id);
                     },
                     window, std::move(id)));
}

// Opens an entry of commands.jsonc where a typed page would open (Navigate): a new tab, a background tab with Cmd, a new tab in front with Cmd+Shift, Split View
// with Shift, and, as for a typed page, the tab the bar was opened for in a blank window (Ctrl+Cmd+N) and on Cmd+L. The placeholders are filled now, from the tab that
// is active now, and the entry's sites are checked again against it (the page may have changed since the row was found); if the finished address is not a valid web
// address, or the entry is not offered for this page any more, the entry does nothing (the bar stays as it is) and the reason is logged once.
//
// An entry that is a chain, a program, or a page with a place of its own (`in`, `space`, or a path) closes the bar the way an action does and runs once the bar has gone
// (command_actions.h): a notice says what it could not do.
void CommandBar::RunUserCommand(const Row& row) {
  auto* browser = browser_.get();
  if (!browser) return;
  const config::CommandEntry* entry = CommandFileEntries::Get().Find(row.user_id);
  auto* active = browser->GetTabStripModel()->GetActiveTab();
  CommandPlanFacts facts;
  facts.title = active ? active->GetContents()->GetTitle() : std::u16string();
  facts.off_the_record = browser->GetProfile()->IsOffTheRecord();
  facts.entries = &CommandFileEntries::Get().entries();
  if (row.command == kProviderRowAction) facts.row = config::ProviderChoice{row.provider_value, row.provider_label, base::UTF16ToUTF8(row.user_text)};
  const CommandEntryRun run = PlanCommandEntryRun(entry, row.runnable, row.user_text, active ? PageURL(active) : GURL(), facts);
  switch (run.kind) {
    case CommandEntryRun::Kind::kNothing:
      if (entry && row.runnable) CommandFileEntries::Get().LogRefusedOnce(entry->id, run.problem);
      return;
    case CommandEntryRun::Kind::kRebuild:
      // The file changed while the bar was open and the entry is gone: nothing runs, and the list shows what is offered now.
      BuildRows(BarRefresh::kElsewhere);
      return;
    case CommandEntryRun::Kind::kOpen:
      break;
    case CommandEntryRun::Kind::kPlaced:
    case CommandEntryRun::Kind::kSteps:
    case CommandEntryRun::Kind::kRun: {
      // Copied before the bar closes: closing may take the row and the list it came from with it.
      auto window = browser_;
      config::CommandEntry chosen = *entry;
      std::u16string typed = row.user_text;
      const CommandBarDestination destination = Destination();
      std::string runs = EntryRunsNow(browser, chosen.id);
      Close(/*committed=*/false);
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(
                         [](base::WeakPtr<BrowserWindowInterface> window, config::CommandEntry entry, std::u16string text, CommandBarDestination destination,
                            std::optional<config::ProviderChoice> picked, std::string runs) {
                           if (!window || !IsNormalWindow(window.get())) return;
                           // A file can change between Return and this task, and a step or a place then means another program than the one that was accepted.
                           if (EntryRunsNow(window.get(), entry.id) != runs) {
                             CommandFileEntries::Get().LogRefusedOnce(entry.id, "it changed just after it was chosen");
                             return;
                           }
                           RunCommandEntry(window.get(), entry, text, destination, std::move(picked));
                         },
                         window, std::move(chosen), std::move(typed), destination, std::move(facts.row), std::move(runs)));
      return;
    }
  }
  AutocompleteMatch match;
  match.destination_url = run.url;
  match.type = AutocompleteMatch::Type::kNavsuggest;
  match.transition = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  Navigate(match, Destination(), /*learn=*/false);
}

void CommandBar::OnCommandEntriesChanged() { ScheduleRefresh(); }

// A saved split view whose pins were not made yet: made, joined and opened once the bar has gone.
void CommandBar::OpenPendingSplit(const std::string& split) {
  auto window = browser_;
  Close(/*committed=*/false);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<BrowserWindowInterface> window, std::string split) {
                       if (window && IsNormalWindow(window.get())) OpenPendingImportedSplit(window.get(), split);
                     },
                     window, split));
}

void CommandBar::OpenPlace(const std::string& space, const std::string& folder) {
  auto window = browser_;
  Close(/*committed=*/false);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(
          [](base::WeakPtr<BrowserWindowInterface> window, std::string space,
             std::string folder) {
            if (!window || !IsNormalWindow(window.get()) || !CanUseSpaces(window.get()))
              return;
            if (!folder.empty()) {
              // Expand the folder and its parents, then show its Space.
              auto* prefs = window->GetProfile()->GetPrefs();
              if (!HasWritableSidebarFolders(prefs)) return;
              const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
              auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
              if (!IsFolderInSpace(draft, spaces, folder, space) ||
                  !ExpandSidebarFolderPath(draft, spaces, folder))
                return;
              prefs->SetDict(kSidebarFoldersPref, std::move(draft));
            }
            if (space != ActiveSpace(window.get())) SwitchSpace(window.get(), space);
            if (window) RefreshSpaces(window.get());
          },
          window, space, folder));
}

// Activates `tab`, first switching to its Space so the visible Space and the
// active tab never disagree (the tab strip does not switch Space by itself).
void ActivateInItsSpace(base::WeakPtr<BrowserWindowInterface> window,
                        base::WeakPtr<tabs::TabInterface> tab) {
  if (!window || !tab || !IsInWindow(window.get(), tab.get())) return;
  // Favorites belong to every Space: switching to one keeps the current Space.
  if (CanUseSpaces(window.get()) && !IsTabInActiveSpace(window.get(), tab.get()))
    SwitchSpace(window.get(), SpaceForTab(window.get(), tab.get()));
  if (!window || !tab || !IsInWindow(window.get(), tab.get())) return;
  auto* model = window->GetTabStripModel();
  if (model->GetActiveTab() != tab.get()) model->ActivateTabAt(model->GetIndexOfTab(tab.get()));
}

// A mod's own page (mod_panel_ids.h): the tab of this Profile that has it, this window's first, else a new tab. A pin that is snoozed stays asleep.
void OpenModPage(BrowserWindowInterface* browser, const std::string& id) {
  if (browser->GetProfile()->IsOffTheRecord()) return;
  const std::string page = ModPageAddress(browser, id);
  if (page.empty()) {
    ShowTextNotice(browser, base::UTF8ToUTF16(base::StrCat({"The mod ", config::ModOfPageCommandId(id), " is not on with a page"})));
    return;
  }
  const auto tab_in = [&page](BrowserWindowInterface* window) -> tabs::TabInterface* {
    for (auto* tab : *window->GetTabStripModel()) {
      if (ShowsModPage(PageURL(tab).spec(), page) && !IsTabAsleep(tab)) return tab;
    }
    return nullptr;
  };
  tabs::TabInterface* found = tab_in(browser);
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (!found && window != browser && window->GetProfile() == browser->GetProfile() && IsNormalWindow(window) && !window->IsDeleteScheduled()) found = tab_in(window);
    return !found;
  });
  if (found) {
    // An unloaded copy of a pin that is open in another window: that page, as from the bar (SwitchToTab).
    if (auto* twin = LoadedTwinElsewhere(found->GetBrowserWindowInterface(), found)) found = twin;
    auto window = found->GetBrowserWindowInterface()->GetWeakPtr();
    const auto tab = found->GetWeakPtr();
    const bool elsewhere = window.get() != browser;
    for (auto* pane : SplitPages(found)) LoadStashed(pane->GetContents());
    ActivateInItsSpace(window, tab);
    if (window && elsewhere && window->GetWindow()) window->GetWindow()->Activate();
    if (window) RefreshSpaces(window.get());
    return;
  }
  auto* active = browser->GetTabStripModel()->GetActiveTab();
  NavigateParams params(browser, GURL(page), ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  // Over a Space's empty state the page opens there, as from the bar.
  params.disposition = active && IsSpaceFiller(active) ? WindowOpenDisposition::kCurrentTab : WindowOpenDisposition::kNewForegroundTab;
  ::Navigate(&params);
}

void RunModCommand(BrowserWindowInterface* browser, const std::string& id) {
  if (config::IsModPageCommandId(id)) {
    OpenModPage(browser, id);
  } else {
    RunModPanelCommand(browser, id);
  }
}

bool IsUntouchedBlankPane(tabs::TabInterface* tab) {
  auto* contents = tab->GetContents();
  auto& controller = contents->GetController();
  const auto* pending = controller.GetPendingEntry();
  if ((pending && !pending->GetURL().IsAboutBlank()) || controller.GetEntryCount() > 1)
    return false;
  const GURL url = contents->GetLastCommittedURL();
  return url.is_empty() || url.IsAboutBlank();
}

void CommandBar::DiscardBlankPane() {
  auto window = browser_;
  if (!window || committed_ || !targets_.blank_pane) return;
  auto* pane = targets_.blank_pane.get();
  if (!IsInWindow(window.get(), pane) || !IsUntouchedBlankPane(pane)) return;
  auto* model = window->GetTabStripModel();
  if (model->closing_all()) return;
  // CLOSE_NONE: an untouched blank pane is not Archive/recently-closed history.
  model->CloseWebContentsAt(model->GetIndexOfTab(pane), TabCloseTypes::CLOSE_NONE);
  if (window && targets_.origin) ActivateInItsSpace(window, targets_.origin);
}

void CommandBar::Close(bool committed) {
  if (closing_) return;
  closing_ = true;
  committed_ |= committed;
  favicon_tracker_.TryCancelAll();
  if (autocomplete_) autocomplete_->Stop(AutocompleteStopReason::kInteraction);
  provider_session_.Reset();
  if (widget_ && !widget_destroying_ && !widget_->IsClosed()) widget_->Hide();
  DiscardBlankPane();
  host_->Retire(this);
}

void CommandBar::OnWidgetDestroying(views::Widget* widget) {
  widget_observation_.Reset();
  row_views_.clear();
  field_ = nullptr;
  pill_ = nullptr;
  hint_ = nullptr;
  separator_ = nullptr;
  list_ = nullptr;
  scroll_ = nullptr;
  contents_ = nullptr;
  widget_destroying_ = true;
  Close(/*committed=*/false);
}

void CommandBar::OnWidgetClosed(views::Widget::ClosedReason) {
  // Esc, click-away/focus loss and window teardown all dismiss without commit.
  Close(/*committed=*/false);
}

// ---------------------------------------------------------------------------
// Entry points.

}  // namespace
}  // namespace crescent

DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::CommandBarHost*)

namespace crescent {
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(CommandBarHost, kCommandBarHostKey)

CommandBarHost* HostFor(BrowserWindowInterface* browser, bool create) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view) return nullptr;
  if (!view->GetProperty(kCommandBarHostKey) && create)
    view->SetProperty(kCommandBarHostKey, std::make_unique<CommandBarHost>(browser));
  return view->GetProperty(kCommandBarHostKey);
}

CommandBar* OpenBar(BrowserWindowInterface* browser) {
  auto* host = HostFor(browser, false);
  return host ? host->bar() : nullptr;
}

// A blank split pane opened here, waiting for the command bar. The mark ends
// with the first navigation that isn't the browser's own blank one, so nothing
// a page does can wear it (page_bar_policy.h, KeepsBlankPaneMark).
class BlankPaneMark : public content::WebContentsUserData<BlankPaneMark>,
                      public content::WebContentsObserver {
 public:
  ~BlankPaneMark() override = default;
  bool valid() const { return valid_; }

  // content::WebContentsObserver:
  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsInPrimaryMainFrame() &&
        !KeepsBlankPaneMark(navigation->GetURL(), navigation->IsRendererInitiated()))
      valid_ = false;
  }

 private:
  friend class content::WebContentsUserData<BlankPaneMark>;
  explicit BlankPaneMark(content::WebContents* contents)
      : content::WebContentsUserData<BlankPaneMark>(*contents), content::WebContentsObserver(contents) {}

  bool valid_ = true;

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(BlankPaneMark);

void OpenSplitPane(BrowserWindowInterface* browser, bool left) {
  auto* host = HostFor(browser, true);
  auto* model = browser->GetTabStripModel();
  if (!host) return;
  // Closing a bar that shows may discard the blank pane it was opened for, which can be the active tab: the active tab is looked at after.
  if (auto* open = host->bar()) open->Close(false);
  auto* active = model->GetActiveTab();
  if (!active) return;
  // Crescent keeps pins out of splits (NewSplitTab would copy the pinned
  // state onto the new pane): a pinned page gets the plain Cmd+T bar.
  if (active->IsPinned()) {
    host->Open(Mode::kNewTab, {});
    return;
  }
  if (const auto split = active->GetSplit()) {
    // Already split: target the neighbour pane. Enter replaces its page
    // (a normal navigation; Back still returns); Esc leaves it unchanged.
    for (auto* pane : model->GetSplitData(*split)->ListTabs()) {
      if (pane != active) {
        host->Open(Mode::kNeighbourPane, {.target = pane->GetWeakPtr()});
        return;
      }
    }
    return;
  }
  if (!chrome::IsCommandEnabled(browser, IDC_NEW_SPLIT_TAB)) return;
  auto origin = active->GetWeakPtr();
  const int index = model->GetIndexOfTab(active);
  // A blank page, not the split tab-picker page chrome::NewSplitTab loads.
  model->delegate()->AddTabAt(GURL(url::kAboutBlankURL), index + 1, /*foreground=*/true,
                              model->GetTabGroupForTab(index), /*pinned=*/false);
  auto* pane = model->GetActiveTab();
  if (!origin || !pane || pane == origin.get() || pane->IsPinned()) return;
  BlankPaneMark::CreateForWebContents(pane->GetContents());
  auto pane_ref = pane->GetWeakPtr();
  const auto split_id = model->AddToNewSplit(
      {model->GetIndexOfTab(origin.get())},
      split_tabs::SplitTabVisualData(split_tabs::SplitTabLayout::kSideBySide),
      split_tabs::SplitTabCreatedSource::kKeyboardShortcut);
  if (!pane_ref || !origin) return;
  if (left) model->ReverseTabsInSplit(split_id);
  model->ActivateTabAt(model->GetIndexOfTab(pane_ref.get()));
  host->Open(Mode::kSplitPane,
             {.target = pane_ref, .blank_pane = pane_ref, .origin = origin});
}

// A third or fourth page, beside `tab`: the split is made again with it, as
// adding a tab to a split does (AddTabToActiveSplit).
void OpenPaneInSplit(BrowserWindowInterface* browser, tabs::TabInterface* tab, bool before) {
  auto* host = HostFor(browser, true);
  if (!host) return;
  auto origin = tab->GetWeakPtr();
  if (auto* open = host->bar()) open->Close(false);
  auto* model = browser->GetTabStripModel();
  // `tab` may be the pane the bar was showing for, and gone now: only `origin` is looked at.
  if (!origin || !origin->IsSplit()) return;
  const split_tabs::SplitTabId split = *origin->GetSplit();
  std::vector<tabs::TabInterface*> members = model->GetSplitData(split)->ListTabs();
  if (members.size() >= static_cast<size_t>(kMaxSplitPanes)) return;
  split_tabs::SplitTabVisualData visual = *model->GetSplitData(split)->visual_data();
  std::vector<double> widths = SavedSplitWidths(browser, members);
  if (widths.empty() && members.size() == 2) widths = {visual.split_ratio(), 1.0 - visual.split_ratio()};
  const auto position = std::ranges::find(members, origin.get()) - members.begin();
  const int at = static_cast<int>(position) + (before ? 0 : 1);
  const auto group = model->GetTabGroupForTab(model->GetIndexOfTab(origin.get()));
  model->RemoveSplit(split);
  const int index = model->GetIndexOfTab(members.front()) + at;
  model->delegate()->AddTabAt(GURL(url::kAboutBlankURL), index, /*foreground=*/true, group, /*pinned=*/false);
  auto* pane = model->GetActiveTab();
  if (!origin || !pane || std::ranges::contains(members, pane) || pane->IsPinned()) return;
  BlankPaneMark::CreateForWebContents(pane->GetContents());
  auto pane_ref = pane->GetWeakPtr();
  members.insert(members.begin() + at, pane);
  std::vector<int> indices;
  for (auto* member : members) indices.push_back(model->GetIndexOfTab(member));
  std::ranges::sort(indices);
  if (!widths.empty()) SaveSplitWidths(browser, members, InsertPane(widths, at));
  visual.set_split_ratio(0.5);
  model->AddToNewSplit(indices, visual, split_tabs::SplitTabCreatedSource::kKeyboardShortcut);
  if (!pane_ref || !origin) return;
  model->ActivateTabAt(model->GetIndexOfTab(pane_ref.get()));
  host->Open(Mode::kSplitPane, {.target = pane_ref, .blank_pane = pane_ref, .origin = origin});
}

// Shift+Enter: the page opens beside the active tab in Split View. Returns
// false where no split can be made (a pin, an existing split).
bool OpenInSplitView(BrowserWindowInterface* browser, const GURL& url) {
  if (!IsNormalWindow(browser)) return false;
  auto* model = browser->GetTabStripModel();
  auto* active = model->GetActiveTab();
  if (!active || active->IsPinned() || active->IsSplit() ||
      !chrome::IsCommandEnabled(browser, IDC_NEW_SPLIT_TAB))
    return false;
  auto origin = active->GetWeakPtr();
  const int index = model->GetIndexOfTab(active);
  model->delegate()->AddTabAt(url, index + 1, /*foreground=*/true,
                              model->GetTabGroupForTab(index), /*pinned=*/false);
  auto* pane = model->GetActiveTab();
  if (!origin || !pane || pane == origin.get() || pane->IsPinned()) return true;
  model->AddToNewSplit({model->GetIndexOfTab(origin.get())},
                       split_tabs::SplitTabVisualData(split_tabs::SplitTabLayout::kSideBySide),
                       split_tabs::SplitTabCreatedSource::kKeyboardShortcut);
  return true;
}

void ShowInBlankWindow(base::WeakPtr<BrowserWindowInterface> window, int attempt) {
  if (!window || !IsNormalWindow(window.get())) return;
  // A just-created window activates asynchronously on macOS; showing the bar
  // first would let that activation dismiss it as "focus lost".
  if (!window->GetWindow()->IsActive() && attempt < 10) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&ShowInBlankWindow, window, attempt + 1),
        base::Milliseconds(50));
    return;
  }
  auto* tab = window->GetTabStripModel()->GetActiveTab();
  CommandBar::Targets targets;
  // Enter navigates the window's untouched first tab instead of adding one.
  if (tab && !tab->IsPinned() && IsNewTabLike(tab->GetContents()->GetLastCommittedURL()) &&
      tab->GetContents()->GetController().GetEntryCount() <= 1)
    targets.target = tab->GetWeakPtr();
  // Read before the call, whose arguments are made in any order.
  const Mode mode = targets.target ? Mode::kBlankWindow : Mode::kNewTab;
  if (auto* host = HostFor(window.get(), true))
    host->Open(mode, std::move(targets));
}

void OpenCommandBarForCommand(BrowserWindowInterface* browser, int command) {
  auto* host = HostFor(browser, true);
  if (!host) return;
  CommandBar* open = host->bar();
  switch (command) {
    case kCommandBarCommand:
      // Single instance; Cmd+T again closes it, as in Arc.
      if (open && (open->mode() == Mode::kNewTab || open->mode() == Mode::kBlankWindow)) {
        open->Close(false);
        return;
      }
      host->Open(Mode::kNewTab, {});
      return;
    case kCommandBarCurrentURLCommand: {
      // Closing first discards an untouched split pane, so the URL shown is
      // the page that remains active.
      if (open) open->Close(false);
      auto* active = browser->GetTabStripModel()->GetActiveTab();
      if (active) host->Open(Mode::kCurrentURL, {.target = active->GetWeakPtr()});
      return;
    }
    case kSplitRightCommandBarCommand:
      if (open && (open->mode() == Mode::kSplitPane || open->mode() == Mode::kNeighbourPane)) {
        open->Close(false);
        return;
      }
      OpenSplitPane(browser, /*left=*/false);
      return;
    case kBlankWindowCommand: {
      if (open) open->Close(false);
      // A new window of the Space: it starts with the Profile's pins.
      RequestWindowPins(browser->GetProfile());
      auto* window = chrome::OpenEmptyWindow(browser->GetProfile(),
                                             /*should_trigger_session_restore=*/false);
      if (window) ShowInBlankWindow(window->GetWeakPtr(), 0);
      return;
    }
  }
}

// The Start Page's tab, if it still shows the Start Page as the active tab
// of a normal window, with no navigation away under way (Enter in the bar).
tabs::TabInterface* StartPageTab(base::WeakPtr<content::WebContents> contents) {
  auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents.get()) : nullptr;
  auto* browser = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!browser || !IsNormalWindow(browser) || !tab->IsActivated()) return nullptr;
  // The page's own address: the tab's (virtual) one reads chrome://newtab, as
  // an extension's new tab page does too.
  if (!IsStartPageURL(contents->GetPrimaryMainFrame()->GetLastCommittedURL())) return nullptr;
  const auto* pending = contents->GetController().GetPendingEntry();
  if (pending && !IsNewTabLike(pending->GetURL()) && !IsScheduledNewTab(contents.get(), pending)) return nullptr;
  return tab;
}

void OpenForStartPage(base::WeakPtr<content::WebContents> contents, std::u16string typed,
                      bool pasted, int attempt) {
  auto* tab = StartPageTab(contents);
  if (!tab) return;
  auto* browser = tab->GetBrowserWindowInterface();
  auto* host = HostFor(browser, true);
  if (!host) return;
  if (auto* open = host->bar(); open && open->target() == tab) {
    open->Type(typed, pasted);
    return;
  }
  // A click that activates the window arrives before the window is active;
  // a bar shown first would close again as "focus lost".
  if (!browser->GetWindow()->IsActive()) {
    if (attempt < 10) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE,
          base::BindOnce(&OpenForStartPage, contents, std::move(typed), pasted, attempt + 1),
          base::Milliseconds(50));
    }
    return;
  }
  host->Open(Mode::kBlankWindow, {.target = tab->GetWeakPtr()}, std::move(typed), pasted);
}

void RunCommandBarWhenActive(base::WeakPtr<BrowserWindowInterface> window, int command,
                             int attempt) {
  if (!window || !IsNormalWindow(window.get())) return;
  if (!window->GetWindow()->IsActive() && attempt < 10) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&RunCommandBarWhenActive, window, command, attempt + 1),
        base::Milliseconds(50));
    return;
  }
  if (CanRunCommandBarCommand(window.get(), command)) OpenCommandBarForCommand(window.get(), command);
}

}  // namespace

bool IsCommandBarCommand(int command) {
  return command == kCommandBarCommand || command == kCommandBarCurrentURLCommand ||
         command == kSplitRightCommandBarCommand || command == kBlankWindowCommand;
}

bool IsCommandBarOpen(BrowserWindowInterface* browser) {
  return IsNormalWindow(browser) && OpenBar(browser);
}

bool IsBlankSplitPickerShowing(BrowserWindowInterface* browser) {
  const CommandBar* const open = IsNormalWindow(browser) ? OpenBar(browser) : nullptr;
  return open && open->mode() == Mode::kSplitPane;
}

bool IsCrescentBlankPane(content::WebContents* contents) {
  auto* mark = contents ? BlankPaneMark::FromWebContents(contents) : nullptr;
  return mark && mark->valid();
}

void AddSplitOnLeft(BrowserWindowInterface* browser) {
  if (IsNormalWindow(browser) && CanRunCommandBarCommand(browser, kSplitRightCommandBarCommand)) OpenSplitPane(browser, /*left=*/true);
}

namespace {

// What a command of commands.jsonc asks of one window (command_actions.h): the facts it fills a program with, the commands it runs, and the pages and paths it opens. A
// host is made for each run and kept by it, so what it remembers is that run's.
class WindowCommandHost final : public CommandActionsHost {
 public:
  // The window's session id, not its address: a new window can be made where a closed one was, and must not be told the closed one's chain is still running.
  explicit WindowCommandHost(BrowserWindowInterface* browser) : browser_(browser->GetWeakPtr()), window_id_(static_cast<uint64_t>(browser->GetSessionID().id())) {}

  uint64_t WindowId() const override { return window_id_; }

  CommandWindowFacts Facts() const override {
    CommandWindowFacts facts;
    auto* browser = browser_.get();
    facts.alive = IsOpenWindow(browser);
    if (!facts.alive) return facts;
    facts.private_window = browser->GetProfile()->IsOffTheRecord();
    if (auto* active = browser->GetTabStripModel()->GetActiveTab()) {
      facts.page = PageURL(active);
      facts.title = base::UTF16ToUTF8(active->GetContents()->GetTitle());
    }
    if (const base::DictValue* record = SpaceRecord(browser, ActiveSpace(browser))) {
      if (const std::string* name = record->FindString("name")) facts.space = *name;
    }
    return facts;
  }

  const std::vector<config::CommandEntry>& Entries() const override { return CommandFileEntries::Get().entries(); }

  config::CommandContext Places() const override { return CommandPlaces(browser_.get()); }

  base::FilePath DeclaredIn(const std::string& file) const override {
    const base::FilePath folder = ConfigFolder();
    return folder.empty() ? folder : folder.AppendASCII(file);
  }

  std::string ProgramsRefusal() const override { return config::ProgramStartRefusal(ThisOs(), ScriptRunner::Get().allowed()); }

  std::string SwitchMode(const std::string& id) override {
    if (!IsOpenWindow(browser_.get())) return "cannot run: the window is closed";
    if (GuestWindow(browser_.get())) return kNoGuestModes;
    return crescent::SwitchMode(id);
  }

  std::string RunCommand(const std::string& id) override {
    auto* browser = browser_.get();
    if (!IsOpenWindow(browser)) return "cannot run: the window is closed";
    // What the window had before: a command that makes a tab (a split pane) is told apart from one that does not by what changed (FreshTab).
    auto* model = browser->GetTabStripModel();
    auto* active = model->GetActiveTab();
    before_active_ = active ? active->GetWeakPtr() : nullptr;
    before_count_ = model->count();
    switch (RunCommandById(browser, id)) {
      case CommandByIdResult::kRan:
        break;
      case CommandByIdResult::kNotRunnable:
        return "cannot be run by this version";
      case CommandByIdResult::kDisabled:
        return "is not available now";
      case CommandByIdResult::kBusy:
        return "cannot run: a split view's page picker is open";
    }
    return std::string();
  }

  void Open(const CommandOpenRequest& request, base::OnceCallback<void(std::string)> done) override {
    auto* browser = browser_.get();
    if (!IsOpenWindow(browser)) {
      std::move(done).Run("the window is closed");
      return;
    }
    if (request.path.empty()) {
      std::move(done).Run(OpenPage(browser, request));
      return;
    }
    // What the path is is looked at off this thread, and the system, which can take a while, opens it: the answer comes when it has.
    const base::FilePath file = base::FilePath::FromUTF8Unsafe(request.path);
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE}, base::BindOnce(&LookAtCommandPath, file, ConfigFolder(), request.file),
                                                 base::BindOnce(&WindowCommandHost::OpenKnownPath, browser_, file, std::move(done)));
  }

  void LookAtPaths(std::vector<CommandPathAsked> paths, base::OnceCallback<void(std::vector<CommandPathFacts>)> done) override {
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
                                                 base::BindOnce(&LookAtCommandPaths, std::move(paths), ConfigFolder()), std::move(done));
  }

  uint64_t RunProgram(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override { return ScriptRunner::Get().Run(std::move(request), std::move(done)); }
  void CancelProgram(uint64_t run) override { ScriptRunner::Get().Cancel(run); }
  void ShowNotice(const std::u16string& text) override {
    if (browser_) ShowTextNotice(browser_.get(), text);
  }

 private:
  static base::FilePath ConfigFolder() {
    ConfigService* service = ConfigService::Get();
    return service ? service->config_folder() : base::FilePath();
  }

  // A window that can still be acted on: it is there, and is not closing.
  static bool IsOpenWindow(BrowserWindowInterface* browser) {
    return browser && IsNormalWindow(browser) && !browser->IsDeleteScheduled() && !browser->GetTabStripModel()->closing_all();
  }

  static void OpenKnownPath(base::WeakPtr<BrowserWindowInterface> window, base::FilePath file, base::OnceCallback<void(std::string)> done, CommandPathFacts facts) {
    if (!IsOpenWindow(window.get())) {
      std::move(done).Run("the window is closed");
      return;
    }
    // The switch as it is now, after the look at the disk.
    const std::string refusal = CommandPathRefusal(file, facts, window->GetProfile()->IsOffTheRecord(), config::ProgramStartRefusal(ThisOs(), ScriptRunner::Get().allowed()));
    if (!refusal.empty()) {
      std::move(done).Run(refusal);
      return;
    }
    platform_util::OpenItem(window->GetProfile(), facts.real, facts.folder ? platform_util::OPEN_FOLDER : platform_util::OPEN_FILE,
                            base::BindOnce(
                                [](base::OnceCallback<void(std::string)> done, platform_util::OpenOperationResult result) {
                                  std::move(done).Run(result == platform_util::OPEN_SUCCEEDED ? std::string() : std::string("the system could not open it"));
                                },
                                std::move(done)));
  }

  // Shows the Space the entry names (by its name, as a link's Space is named) so the page opens in it; empty when it does, else why not.
  std::string ShowSpaceNamed(BrowserWindowInterface* browser, const std::string& name) const {
    if (!CanUseSpaces(browser)) return "this window has no Spaces";
    const std::vector<config::SpaceName> spaces = SpaceNamesFromRegistry(browser->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref));
    for (const config::SpaceName& space : spaces) {
      if (space.name.empty() || !config::SameName(space.name, name)) continue;
      if (space.id != ActiveSpace(browser) && !SwitchSpace(browser, space.id)) return "it could not switch to the Space " + name;
      return std::string();
    }
    return "this Profile has no Space named " + name;
  }

  // The tab the last command of the run made, while it is still the active one and nothing has been shown in it: after split.create, the pane that waits for a page.
  // Null when the last command made none (the active tab is the one it had, or the window has no more tabs than it had).
  tabs::TabInterface* FreshTab(BrowserWindowInterface* browser) const {
    auto* model = browser->GetTabStripModel();
    auto* active = model->GetActiveTab();
    if (!active || active == before_active_.get() || model->count() <= before_count_) return nullptr;
    return active->GetContents()->GetController().GetEntryCount() <= 1 ? active : nullptr;
  }

  std::string OpenPage(BrowserWindowInterface* browser, const CommandOpenRequest& request) {
    if (!request.space.empty()) {
      const std::string problem = ShowSpaceNamed(browser, request.space);
      if (!problem.empty()) return problem;
    }
    // The pane a command made waits for its page: the page goes there, and not into a second tab.
    if (request.after_command && request.in == config::OpenIn::kTab) {
      if (tabs::TabInterface* fresh = FreshTab(browser)) {
        NavigateParams params(browser, request.url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
        params.disposition = WindowOpenDisposition::kCurrentTab;
        params.source_contents = fresh->GetContents();
        params.tabstrip_add_types = AddTabTypes::ADD_ACTIVE;
        ::Navigate(&params);
        fresh->GetContents()->Focus();
        return std::string();
      }
    }
    CommandBarDestination destination = request.in_set ? CommandBarDestination::kNewTab : request.destination;
    switch (request.in) {
      case config::OpenIn::kWindow: {
        // A new window of the Profile starts with the Profile's pins, as Cmd+N does.
        RequestWindowPins(browser->GetProfile());
        NavigateParams params(browser->GetProfile(), request.url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
        params.disposition = WindowOpenDisposition::kNewWindow;
        ::Navigate(&params);
        return std::string();
      }
      case config::OpenIn::kSplit:
        return OpenInSplitView(browser, request.url) ? std::string() : std::string("a split cannot be made here: the tab is pinned or already split");
      case config::OpenIn::kBackground:
        destination = CommandBarDestination::kBackgroundTab;
        break;
      case config::OpenIn::kTab:
        break;
    }
    if (destination == CommandBarDestination::kSplitView) {
      if (OpenInSplitView(browser, request.url)) return std::string();
      destination = CommandBarDestination::kNewTab;
    }
    auto* active = browser->GetTabStripModel()->GetActiveTab();
    NavigateParams params(browser, request.url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
    // Over a Space's empty state the page opens there, as from the bar.
    const bool over_filler = destination == CommandBarDestination::kDefault && active && IsSpaceFiller(active);
    params.disposition = over_filler                                          ? WindowOpenDisposition::kCurrentTab
                         : destination == CommandBarDestination::kBackgroundTab ? WindowOpenDisposition::kNewBackgroundTab
                                                                              : WindowOpenDisposition::kNewForegroundTab;
    params.tabstrip_add_types = AddTabTypes::ADD_ACTIVE;
    ::Navigate(&params);
    return std::string();
  }

  base::WeakPtr<BrowserWindowInterface> browser_;
  uint64_t window_id_ = 0;
  base::WeakPtr<tabs::TabInterface> before_active_;
  int before_count_ = 0;
};

}  // namespace

std::string RunCommandEntry(BrowserWindowInterface* browser, const config::CommandEntry& entry, std::u16string_view text, CommandBarDestination destination,
                            std::optional<config::ProviderChoice> row) {
  if (!IsNormalWindow(browser)) return "the window is closed";
  CommandRunRequest request;
  request.entry = entry;
  request.text = std::u16string(text);
  request.destination = destination;
  request.row = std::move(row);
  return CommandActions::Get().Run(std::make_shared<WindowCommandHost>(browser), std::move(request));
}

void RunCommandFileEntry(BrowserWindowInterface* browser, const std::string& id) {
  if (!IsNormalWindow(browser)) return;
  // A key of keybindings.toml bound to a mod's panel or page (mod_panel_ids.h).
  if (config::IsModCommandId(id)) {
    RunModCommand(browser, id);
    return;
  }
  // A key bound to a boost's command: nothing where no boost that runs on the page has it.
  if (id.starts_with("boost.")) {
    if (auto* active = browser->GetTabStripModel()->GetActiveTab()) RunSuperBoostCommand(active->GetContents(), id);
    return;
  }
  const config::CommandEntry* entry = CommandFileEntries::Get().Find(id);
  if (!entry) return;
  auto* active = browser->GetTabStripModel()->GetActiveTab();
  CommandPlanFacts facts;
  facts.title = active ? active->GetContents()->GetTitle() : std::u16string();
  facts.off_the_record = browser->GetProfile()->IsOffTheRecord();
  facts.entries = &CommandFileEntries::Get().entries();
  const CommandKeyPress press = PlanCommandKeyPress(*entry, MenuFileEntries::Get().OverrideOf(entry->id), CommandPageURL(active ? PageURL(active) : GURL()), facts);
  // A private or guest window does not hand the page's address, host or title to a program: the key says so, as the bar's own row would not have been there.
  if (press.kind == CommandKeyPress::Kind::kNotOffered) {
    ShowTextNotice(browser, base::UTF8ToUTF16(CommandNotOfferedText(entry->title)));
    return;
  }
  auto* host = HostFor(browser, true);
  if (!host) return;
  if (auto* open = host->bar()) open->Close(false);
  switch (press.kind) {
    case CommandKeyPress::Kind::kNothing:
      CommandFileEntries::Get().LogRefusedOnce(entry->id, press.problem);
      return;
    case CommandKeyPress::Kind::kNotOffered:
      return;  // said above
    case CommandKeyPress::Kind::kWaitInBar:
      // A search entry that is offered here: the bar waits for the text, as when the alias is typed there. The word is the one a hidden entry is selected by, so a key
      // bound to an entry that menus.toml hides still finds it.
      host->Open(Mode::kNewTab, {}, press.bar.prefill, /*pasted=*/true, press.bar.bound_id, press.bar.bound_word);
      return;
    case CommandKeyPress::Kind::kRunner:
      // A key has no bar to wait for: it runs now, and a notice says what it could not do.
      RunCommandEntry(browser, *entry, {}, CommandBarDestination::kDefault);
      return;
    case CommandKeyPress::Kind::kOpen:
      break;
  }
  NavigateParams params(browser, press.url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  // Over a Space's empty state the page opens there, as from the bar.
  params.disposition = active && IsSpaceFiller(active) ? WindowOpenDisposition::kCurrentTab : WindowOpenDisposition::kNewForegroundTab;
  ::Navigate(&params);
}

void OpenSplitPaneBeside(BrowserWindowInterface* browser, tabs::TabInterface* tab, bool before) {
  if (!IsNormalWindow(browser) || !tab) return;
  auto* model = browser->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) return;
  const int pages = tab->IsSplit()
                        ? static_cast<int>(model->GetSplitData(*tab->GetSplit())->ListTabs().size())
                        : 1;
  if (!PageCanTakeSplitNeighbour(tab->IsPinned(), pages, kMaxSplitPanes)) return;
  model->ActivateTabAt(index);
  if (tab->IsSplit()) OpenPaneInSplit(browser, tab, before);
  else OpenSplitPane(browser, before);
}

bool CanRunCommandBarCommand(BrowserWindowInterface* browser, int command) {
  if (!browser) return false;
  const bool normal = IsNormalWindow(browser);
  auto* active = normal ? browser->GetTabStripModel()->GetActiveTab() : nullptr;
  switch (command) {
    case kCommandBarCommand:
      // PWA, popup and devtools windows keep the old Cmd+T (new tab).
      return normal || chrome::IsCommandEnabled(browser, IDC_NEW_TAB);
    case kCommandBarCurrentURLCommand:
      return normal ? active != nullptr : chrome::IsCommandEnabled(browser, IDC_FOCUS_LOCATION);
    case kSplitRightCommandBarCommand:
      return normal && active &&
             (IsCommandBarOpen(browser) || active->IsSplit() || active->IsPinned() ||
              chrome::IsCommandEnabled(browser, IDC_NEW_SPLIT_TAB));
    case kBlankWindowCommand:
      return chrome::IsCommandEnabled(browser, IDC_NEW_WINDOW);
  }
  return false;
}

void OpenCommandBarForStartPage(content::WebContents* contents, const std::u16string& typed,
                                bool pasted) {
  if (contents) OpenForStartPage(contents->GetWeakPtr(), typed, pasted, 0);
}

CommandByIdResult RunCommandById(BrowserWindowInterface* browser, std::string_view id) {
  const std::optional<RegisteredTarget> target = RegisteredTargetOf(id);
  if (!target) return CommandByIdResult::kNotRunnable;
  // Whatever runs now would close the bar, and a bar that shows a new split pane's picker takes the pane's blank page with it.
  if (IsBlankSplitPickerShowing(browser)) return CommandByIdResult::kBusy;
  if (target->command == kSplitRightCommandBarCommand) {
    if (!CanRunCommandBarCommand(browser, kSplitRightCommandBarCommand)) return CommandByIdResult::kDisabled;
    OpenSplitPane(browser, target->left);
  } else if (target->command == kWelcomeAction) {
    ShowCrescentWelcome(browser);
  } else if (target->command == kGuideAction) {
    ShowCrescentGuide(browser);
  } else if ((target->command == kModeOffAction || target->command == kModeShowAction) && GuestWindow(browser)) {
    return CommandByIdResult::kDisabled;
  } else if (target->command == kModeOffAction) {
    SwitchModeInWindow(browser, config::kModeOff);
  } else if (target->command == kModeShowAction) {
    ShowModesInCommandBar(browser);
  } else {
    if (!chrome::IsCommandEnabled(browser, target->command)) return CommandByIdResult::kDisabled;
    // Its key runs on every page and says when there is nothing to copy; here the next step or the script must not go on with the old clipboard.
    if (IsCopyLinkCommand(target->command) && !CurrentPageHasLink(browser)) return CommandByIdResult::kDisabled;
    chrome::ExecuteCommand(browser, target->command);
  }
  return CommandByIdResult::kRan;
}

void SwitchModeInWindow(BrowserWindowInterface* browser, const std::string& id) {
  if (!IsNormalWindow(browser)) return;
  const ConfigService* service = ConfigService::Get();
  const config::Mode* before = service ? service->active_mode() : nullptr;
  const std::string was = before ? before->title : std::string();
  std::string said = GuestWindow(browser) ? std::string(kNoGuestModes) : SwitchMode(id);
  if (!said.empty()) {
    said[0] = base::ToUpperASCII(said[0]);
  } else if (id == config::kModeOff) {
    said = was.empty() ? std::string("No mode is on") : was + " off";
  } else if (const config::Mode* now = service ? service->active_mode() : nullptr) {
    said = now->title + " on";
  }
  if (!said.empty()) ShowTextNotice(browser, base::UTF8ToUTF16(said));
}

void ToggleMode(BrowserWindowInterface* browser, const std::string& id) {
  const ConfigService* service = ConfigService::Get();
  // Only a mode that is on turns off: a saved one that has not read is asked for again, and says why it cannot be.
  SwitchModeInWindow(browser, service && service->active_mode_id() == id && service->active_mode() ? std::string(config::kModeOff) : id);
}

void ShowModesInCommandBar(BrowserWindowInterface* browser) {
  if (!IsNormalWindow(browser) || IsBlankSplitPickerShowing(browser)) return;
  if (GuestWindow(browser)) {
    ShowTextNotice(browser, u"Modes cannot be switched in a Guest window");
    return;
  }
  auto* host = HostFor(browser, true);
  if (!host) return;
  if (!host->bar()) host->Open(Mode::kNewTab, {});
  if (CommandBar* bar = host->bar()) bar->ShowModes();
}

void RunCommandBarCommand(BrowserWindowInterface* browser, int command) {
  if (!CanRunCommandBarCommand(browser, command)) return;
  if (!IsNormalWindow(browser)) {
    // Old behaviour outside normal tabbed windows.
    const int fallback = command == kCommandBarCommand ? IDC_NEW_TAB
                         : command == kCommandBarCurrentURLCommand ? IDC_FOCUS_LOCATION
                         : command == kBlankWindowCommand ? IDC_NEW_WINDOW
                                                          : 0;
    if (fallback && chrome::IsCommandEnabled(browser, fallback))
      chrome::ExecuteCommand(browser, fallback);
    return;
  }
  // A window being deminiaturized, switched to or created activates
  // asynchronously; a bar shown first would be dismissed as "focus lost".
  if (command != kBlankWindowCommand && !browser->GetWindow()->IsActive()) {
    RunCommandBarWhenActive(browser->GetWeakPtr(), command, 0);
    return;
  }
  OpenCommandBarForCommand(browser, command);
}

}  // namespace crescent
