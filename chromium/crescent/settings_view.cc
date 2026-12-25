// Copyright 2026 Crescent Authors. MIT License.
// Independently implemented from observed Arc settings; no source/assets copied.
#include "crescent/subtle_scroll.h"
#include "crescent/command_bar_scope.h"
#include "crescent/url_display.h"
#include "crescent/content_blocking_mirror.h"
#include "crescent/content_blocking_policy.h"
#include "crescent/crescent_export.h"
#include "crescent/crescent_export_writer.h"
#include "crescent/imported_state.h"
#include "cc/paint/paint_flags.h"
#include "crescent/page_frame.h"
#include "crescent/tab_appearance.h"
#include "crescent/tab_appearance.h"
#include "crescent/prism_views.h"
#include "crescent/themes.h"
#include "crescent/theme_choices.h"
#include "crescent/config_link_text.h"
#include "crescent/theme_sync_browser.h"
#include "crescent/space_theme_editor.h"
#include "cc/paint/paint_shader.h"
#include "cc/paint/path_effect.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "crescent/cloud_account.h"
#include "crescent/command_actions.h"
#include "crescent/command_registry.h"
#include "crescent/command_bar_rank.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_service.h"
#include "crescent/crash_note.h"
#include "crescent/themed_service.h"
#include "crescent/menu_file_entries.h"
#include "crescent/safe_mode.h"
#include "crescent/notices.h"
#include "crescent/file_settings.h"
#include "chrome/browser/platform_util.h"
#include "crescent/cloud_account_policy.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/hub_rediscovery_policy.h"
#include "crescent/workspace_prefs.h"
#include "crescent/hub_routes.h"
#include "crescent/phone_sync.h"
#include "crescent/vpn_route.h"
#include "crescent/recovery_kit_file.h"
#include "crescent/profile_delete.h"
#include "crescent/phone_sync_model.h"
#include "crescent/default_browser.h"
#include "crescent/download_rules.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "crescent/workspace_commands.h"
#include "crescent/library_profile_observer.h"
#include "crescent/browser_import.h"
#include "crescent/settings_policy.h"
#include "crescent/link_file_routes.h"
#include "crescent/rules_browser.h"
#include "crescent/rules_file.h"
#include "crescent/link_routing.h"
#include "crescent/settings_actions.h"
#include "crescent/settings_pref_observations.h"
#include "crescent/settings_features.h"
#include "crescent/settings_profile_counts.h"
#include "crescent/settings_icons.h"
#include "crescent/prism_mark.h"
#include "crescent/onboarding.h"
#include "crescent/settings_shortcut_catalog.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/shortcut_tooltip_policy.h"
#include "crescent/sidebar_commands.h"
#include "crescent/snapshot_store.h"
#include "crescent/superboost_policy.h"
#include "crescent/superboost_service.h"
#include "crescent/superboost_site.h"
#include "chrome/app/chrome_command_ids.h"
#include <algorithm>
#include <array>
#include <map>
#include <utility>
#include <cstdint>
#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/i18n/time_formatting.h"
#include "base/callback_list.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/scoped_multi_source_observation.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/json/json_writer.h"
#include "build/build_config.h"
#include "crescent/mass_removal_policy.h"
#include "crescent/user_file_save.h"
#if BUILDFLAG(IS_MAC)
#include "crescent/desktop_sync_join.h"
#include "crescent/hosted_follow.h"
#include "crescent/hosted_move.h"
#include "crescent/hosted_move_text.h"
#include "crescent/plan_end.h"
#include "crescent/plan_end_cover.h"
#include "crescent/plan_end_gate.h"
#include "crescent/plan_end_text.h"
#include "crescent/hub_move.h"
#include "crescent/mac_sync.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/folder_registry.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/sessions/session_restore.h"
#include "crescent/profile_restoring.h"
#include "ui/base/ime/text_input_type.h"
#include "ui/views/controls/progress_bar.h"
#endif
#include "third_party/blink/public/common/page/page_zoom.h"
#include "chrome/browser/ui/zoom/chrome_zoom_level_prefs.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/ui/select_file_policy/chrome_select_file_policy.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_attributes_storage_observer.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/ui/webui/profile_helper.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/browser/prefs/session_startup_pref.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_command_controller.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "components/tabs/public/tab_interface.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/translate/core/browser/translate_pref_names.h"
#include "components/translate/core/browser/translate_prefs.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/pref_names.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_service.h"
#include "components/input/native_web_keyboard_event.h"
#include "components/search_engines/template_url.h"
#include "components/search_engines/template_url_service.h"
#include "components/search_engines/template_url_service_observer.h"
#include "components/search_engines/template_url_starter_pack_data.h"
#include "components/vector_icons/vector_icons.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/gfx/text_constants.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/simple_combobox_model.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "ui/base/class_property.h"
#include "ui/views/background.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/animation/ink_drop.h"
#include "ui/views/controls/button/checkbox.h"
#include "ui/views/controls/button/radio_button.h"
#include "ui/views/controls/combobox/combobox.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/bubble/bubble_dialog_model_host.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/color/color_provider_key.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/layout_provider.h"
#include "ui/views/window/dialog_delegate.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/view_tracker.h"
#include "ui/views/view_utils.h"
#include "ui/gfx/image/image_skia.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include <native/core/config/command_registry.h>
#include <native/core/config/keybindings_page.h>
#if !BUILDFLAG(IS_WIN)
#include "crescent/shared_files_dialog.h"
#include "crescent/code_trust_prompt.h"
#include "crescent/config_history.h"
#include "crescent/mods_engine.h"
#include "crescent/start_pages.h"
#include "crescent/start_pages_profile.h"
#include "crescent/pages_profile.h"
#include "crescent/pages_service.h"
#include "crescent/secret_field.h"
#include "crescent/secrets_service.h"
#include "crescent/start_slot.h"
#include <native/core/config/code_item.h>
#include <native/core/config/command_alone.h>
#include <native/core/config/pages_map.h>
#include <native/core/config/secret_uses.h>
#include <native/core/config/secrets.h>
#include "crescent/control_service.h"
#include "native/core/control/grants.h"
#include "native/core/control/script_log.h"
#include "native/core/control/script_runs.h"
#endif
#if BUILDFLAG(IS_MAC)
#include "ui/base/hit_test.h"
#include "ui/views/widget/native_widget_mac.h"
#include "ui/views/window/frame_view.h"
#include "components/remote_cocoa/common/native_widget_ns_window.mojom.h"
#endif

struct CrescentSettingsWindow {
  base::WeakPtr<views::Widget> widget;
  ~CrescentSettingsWindow() {
    if (widget && !widget->IsClosed()) widget->Close();
  }
};
DEFINE_UI_CLASS_PROPERTY_TYPE(CrescentSettingsWindow*)

namespace crescent {
#if BUILDFLAG(IS_MAC)
// settings_platform_mac.mm: the window's title bar as tall as a toolbar, so the traffic lights sit centred in the bar above the page.
void ConfigureSettingsWindowChrome(gfx::NativeWindow window);
#endif
namespace {
bool ShowCrescentSettingsAt(BrowserWindowInterface* browser, size_t section, size_t sub, bool navigate);
// settings.toml's [search] suggestions is Chromium's own preference; its map names it by string (native/core/config/settings_map.cc).
static_assert(std::string_view(prefs::kSearchSuggestEnabled) == std::string_view(kSearchSuggestPref), "the map's name for search suggestions is Chromium's");
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(CrescentSettingsWindow, kSettingsWindow)
// Settings' look is modelled on a grouped sidebar settings window: a sidebar of pages, inset grouped lists, section headers above the groups.
constexpr SkColor kSurface = SkColorSetRGB(32, 31, 31);          // the page behind the groups (active window)
constexpr SkColor kSurfaceInactive = SkColorSetRGB(36, 34, 34);  // and while the window is not the active one
constexpr SkColor kSidebar = SkColorSetRGB(44, 43, 40);
constexpr SkColor kCard = SkColorSetRGB(38, 37, 37);              // a group
constexpr SkColor kLine = SkColorSetRGB(64, 63, 63);              // separators inside a group
constexpr SkColor kButton = SkColorSetRGB(58, 57, 57);            // small secondary buttons
constexpr SkColor kText = SkColorSetRGB(228, 227, 226);
constexpr SkColor kMuted = SkColorSetRGB(140, 140, 140);
constexpr SkColor kAccent = SkColorSetRGB(73, 95, 250);
constexpr int kPagesSidebarWidth = 196;
constexpr int kToolbarHeight = 52;
constexpr int kRowHeight = 42;
constexpr int kRowPadding = 7;  // above and below a row's content
// The chip a VPN provider's logo sits on: light, so a dark mark (Tailscale, WireGuard) stays visible on Settings' dark cards.
constexpr SkColor kLogoChip = SkColorSetRGB(244, 244, 246);

// A small window in Settings > Appearance that shows the choices as they are:
// the sidebar's edge, its rows' height and spacing, its Favorites, a tab not
// loaded, and how the page sits in the window. Redrawn whenever they change.
class AppearancePreview : public views::View {
  METADATA_HEADER(AppearancePreview, views::View)

 public:
  struct Choices {
    int frame = 0;      // PageFrame
    int scale = kDefaultTabScale;
    int spacing = kDefaultTabSpacing;
    int favorites = kDefaultFavoriteColumns;
    bool dim_unloaded = false;
    bool on_right = false;
  };
  explicit AppearancePreview(Choices choices) : choices_(choices) {
    SetPreferredSize(gfx::Size(300, 150));
    GetViewAccessibility().SetRole(ax::mojom::Role::kImage);
    GetViewAccessibility().SetName(Description());
  }

  // Text for a screen reader: the choices in words.
  std::u16string Description() const {
    static constexpr std::array<const char16_t*, 3> kSize = {u"compact", u"default", u"large"};
    static constexpr std::array<const char16_t*, 3> kGap = {u"tight", u"default", u"roomy"};
    return std::u16string(u"Preview: sidebar on the ") + (choices_.on_right ? u"right" : u"left") + u", " +
           kSize[static_cast<size_t>(ParseTabScale(choices_.scale))] + u" rows, " +
           kGap[static_cast<size_t>(ParseTabSpacing(choices_.spacing))] + u" spacing, " +
           base::NumberToString16(ParseFavoriteColumns(choices_.favorites)) + u" Favorites per row";
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::Rect all = GetLocalBounds();
    const auto fill = [&](const gfx::Rect& rect, SkColor color, float radius) {
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(color);
      if (radius > 0) {
        canvas->DrawRoundRect(rect, radius, flags);
      } else {
        canvas->DrawRect(gfx::RectF(rect), flags);
      }
    };
    fill(all, kSurface, 8);
    constexpr int kSidebarWidth = 104;
    const gfx::Rect sidebar(choices_.on_right ? all.right() - kSidebarWidth : all.x(), all.y(), kSidebarWidth, all.height());
    fill(sidebar, SkColorSetA(kLine, 150), choices_.on_right ? 0 : 0);
    // The page: a rounded or square card with a margin, or all the rest.
    const PageFrame frame = ParsePageFrame(choices_.frame);
    gfx::Rect page(choices_.on_right ? all.x() : sidebar.right(), all.y(), all.width() - kSidebarWidth, all.height());
    const int inset = PageFrameInset(frame, 6);
    page.Inset(gfx::Insets(inset));
    const int radius = PageFrameRadius(frame, 7);
    fill(page, kCard, static_cast<float>(radius));
    // The bar above the page: navigation, the address and the page's buttons.
    const gfx::Rect bar(page.x(), page.y(), page.width(), 14);
    fill(bar, SkColorSetA(kLine, 255), static_cast<float>(radius));
    fill(gfx::Rect(bar.x(), bar.bottom() - radius, bar.width(), radius), SkColorSetA(kLine, 255), 0);
    for (int dot = 0; dot < 3; ++dot) fill(gfx::Rect(bar.x() + 6 + dot * 8, bar.y() + 5, 4, 4), SkColorSetA(kText, 150), 2);
    fill(gfx::Rect(bar.CenterPoint().x() - 22, bar.y() + 5, 44, 4), SkColorSetA(kText, 120), 2);
    for (int dot = 0; dot < 2; ++dot) fill(gfx::Rect(bar.right() - 10 - dot * 8, bar.y() + 5, 4, 4), SkColorSetA(kText, 150), 2);
    for (int line = 0; line < 4; ++line) {
      fill(gfx::Rect(page.x() + 10, bar.bottom() + 8 + line * 12, line == 0 ? 90 : 120 - line * 12, 5), SkColorSetA(kText, 60), 2);
    }
    // The sidebar: Favorites, then rows at half size.
    int y = sidebar.y() + 8;
    const int columns = ParseFavoriteColumns(choices_.favorites);
    const int gap = 3;
    const int tile = (kSidebarWidth - 16 - gap * (columns - 1)) / columns;
    for (int i = 0; i < columns; ++i)
      fill(gfx::Rect(sidebar.x() + 8 + i * (tile + gap), y, tile, std::min(tile, 18)), SkColorSetA(kText, 70), 3);
    y += std::min(tile, 18) + 8;
    const int row = TabRowHeightFor(choices_.scale) / 2;
    const int row_gap = TabRowGapFor(choices_.spacing);  // Not halved: Tight and Default must look different.
    for (int i = 0; i < 6 && y + row <= all.bottom() - 6; ++i) {
      const bool selected = i == 2;
      const bool unloaded = i == 3 && choices_.dim_unloaded;  // Within view at every size.
      const gfx::Rect bounds(sidebar.x() + 6, y, kSidebarWidth - 12, row);
      if (selected) fill(bounds, SkColorSetA(kAccent, 120), 3);
      fill(gfx::Rect(bounds.x() + 5, bounds.y() + (row - 7) / 2, 7, 7), SkColorSetA(kText, unloaded ? 50 : 170), 3.5f);
      fill(gfx::Rect(bounds.x() + 17, bounds.y() + (row - 4) / 2, 50 + (i * 7) % 20, 4), SkColorSetA(kText, unloaded ? 45 : 140), 2);
      y += row + row_gap;
    }
  }

 private:
  Choices choices_;
};
BEGIN_METADATA(AppearancePreview)
END_METADATA
// The pages, in the order of the sidebar.
enum Page : size_t {
  kPageGeneral, kPageAccount, kPageTabs, kPagePrivacy, kPageProfiles, kPageLinks, kPageAppearance, kPageShortcuts, kPageAdvanced,
  kPageSuperBoosts,  // These two are last, so that the pages other code names by number (kPagePrivacy) keep theirs.
  kPageMods,
  kPagePages,
};
static_assert(kPagePrivacy == kSettingsPrivacySection, "content_blocking_policy.h names the Privacy page by number");
constexpr std::array<std::u16string_view, 12> kSections = {
    u"General", u"Account", u"Tabs", u"Privacy", u"Profiles", u"Links", u"Appearance", u"Shortcuts", u"Advanced", u"SuperBoosts", u"Mods", u"Pages"};
constexpr std::array<const gfx::VectorIcon*, 12> kSectionIcons = {
    &vector_icons::kSettingsIcon, &vector_icons::kAccountCircleIcon, &kTabIcon, &vector_icons::kShieldIcon,
    &vector_icons::kPersonTextIcon, &vector_icons::kLinkIcon, &kBrushFilledIcon, &vector_icons::kKeyboardIcon,
    &vector_icons::kTuneIcon, &kBoltIcon, &vector_icons::kExtensionFilledIcon, &vector_icons::kDescriptionIcon};

void StyleLabel(views::Label* label, SkColor color, int size_delta) {
  label->SetSubpixelRenderingEnabled(false);
  label->SetEnabledColor(color);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetMultiLine(true);
  label->SetAllowCharacterBreak(true);
  if (size_delta) label->SetFontList(label->font_list().DeriveWithSizeDelta(size_delta));
}

// A secondary button: a small rounded rectangle, light text, at the end of a row or under a group.
void StyleButton(views::LabelButton* button) {
  button->SetTextSubpixelRenderingEnabled(false);
  button->SetEnabledTextColors(kText);
  button->SetBackground(views::CreateRoundedRectBackground(kButton, 6));
  button->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(6, 12)));
  button->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
  views::FocusRing::Install(button);
}

void StyleToggle(views::ToggleButton* toggle) {
  toggle->SetThumbOnColor(SK_ColorWHITE);
  toggle->SetThumbOffColor(SK_ColorWHITE);
  toggle->SetTrackOnColor(kAccent);
  toggle->SetTrackOffColor(SkColorSetRGB(80, 79, 78));
}

// The main button of a sheet: the accent, with white text.
void StyleAccentButton(views::LabelButton* button) {
  StyleButton(button);
  button->SetEnabledTextColors(SK_ColorWHITE);
  button->SetBackground(views::CreateRoundedRectBackground(kAccent, 6));
}

// A switch as the system draws one: a 38 by 22 track, fully rounded, with a white round knob that has a slight shadow. On is the accent; off is grey. It is a toggle button in
// every other way (its role, name, state, callback and keyboard use).
class SettingsSwitch : public views::ToggleButton {
  METADATA_HEADER(SettingsSwitch, views::ToggleButton)
 public:
  SettingsSwitch() { views::InkDrop::Get(this)->SetMode(views::InkDropHost::InkDropMode::OFF); }
  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override { return gfx::Size(42, 26); }
 protected:
  gfx::Rect GetTrackBounds() const override {
    gfx::Rect track(GetContentsBounds());
    track.ClampToCenteredSize(gfx::Size(38, 22));
    return track;
  }
  // The knob is 18 pt, 2 pt in from the track's ends, and a little more for the shadow it draws around itself.
  gfx::Rect GetThumbBounds() const override {
    const gfx::Rect track = GetTrackBounds();
    const int x = track.x() + 2 + static_cast<int>(GetAnimationProgress() * (track.width() - 4 - 18));
    gfx::Rect knob(x, track.y() + 2, 18, 18);
    knob.Outset(2);
    return knob;
  }
};
BEGIN_METADATA(SettingsSwitch)
END_METADATA

// A 20 pt coloured rounded square with a white glyph, as in a system settings list.
std::unique_ptr<views::View> MakeChip(const gfx::VectorIcon& icon, SkColor color) {
  auto chip = std::make_unique<views::View>();
  auto* layout = chip->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
  layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  chip->SetPreferredSize(gfx::Size(20, 20));
  chip->SetBackground(views::CreateRoundedRectBackground(color, 5));
  auto* image = chip->AddChildView(std::make_unique<views::ImageView>());
  image->SetImage(ui::ImageModel::FromVectorIcon(icon, SK_ColorWHITE, 13));
  return chip;
}

// One page of the sidebar: an outline icon and the page's name; the page on show is filled with the accent.
class SettingsTabButton : public views::Button {
  METADATA_HEADER(SettingsTabButton, views::Button)
 public:
  SettingsTabButton(PressedCallback callback, size_t section)
      : views::Button(std::move(callback)), section_(section) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(0, 12, 0, 8), 10));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    image_ = AddChildView(std::make_unique<views::ImageView>());
    image_->SetImageSize(gfx::Size(16, 16));
    label_ = AddChildView(std::make_unique<views::Label>(std::u16string(kSections[section])));
    label_->SetSubpixelRenderingEnabled(false);
    label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    SetPreferredSize(gfx::Size(kPagesSidebarWidth - 20, 28));
    SetFocusBehavior(FocusBehavior::ALWAYS);
    views::FocusRing::Install(this);
    GetViewAccessibility().SetName(std::u16string(kSections[section]));
    SetSelected(false);
  }
  void StateChanged(ButtonState old_state) override {
    views::Button::StateChanged(old_state);
    ShowBackground();
  }
  void SetSelected(bool selected) {
    selected_ = selected;
    // Hover and press belong to the pointer: an accessibility or keyboard press leaves neither behind.
    if (!IsMouseHovered() && GetState() != STATE_NORMAL) SetState(STATE_NORMAL);
    const SkColor color = selected ? SK_ColorWHITE : kText;
    label_->SetEnabledColor(color);
    image_->SetImage(ui::ImageModel::FromVectorIcon(*kSectionIcons[section_], color, 16));
    ShowBackground();
  }
 private:
  // The accent when it is the page on show; a little lighter than the sidebar under the pointer, and lighter still while pressed.
  void ShowBackground() {
    if (selected_) SetBackground(views::CreateRoundedRectBackground(kAccent, 7));
    else if (GetState() == STATE_PRESSED && IsMouseHovered()) SetBackground(views::CreateRoundedRectBackground(SkColorSetARGB(38, 255, 255, 255), 7));
    else if (GetState() == STATE_HOVERED && IsMouseHovered()) SetBackground(views::CreateRoundedRectBackground(SkColorSetARGB(20, 255, 255, 255), 7));
    else SetBackground(nullptr);
  }
  bool selected_ = false;
  size_t section_;
  raw_ptr<views::ImageView> image_ = nullptr;
  raw_ptr<views::Label> label_ = nullptr;
};
BEGIN_METADATA(SettingsTabButton)
END_METADATA

// The page inside the scroll view. The scroll view asks for its size with the height of its window as a bound, and a box layout then shrinks what does not fit; a page is as tall as its
// groups are and scrolls instead, so the height is never a bound.
class SettingsBody : public views::View {
  METADATA_HEADER(SettingsBody, views::View)
 public:
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available_size) const override {
    return views::View::CalculatePreferredSize(views::SizeBounds(available_size.width(), views::SizeBound()));
  }
};
BEGIN_METADATA(SettingsBody)
END_METADATA

// An inset grouped list: rounded, one shade above the page, a hairline between its rows.
class SettingsGroup : public views::View {
  METADATA_HEADER(SettingsGroup, views::View)
 public:
  explicit SettingsGroup(bool filled = true) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
    if (filled) SetBackground(views::CreateRoundedRectBackground(kCard, 10));
  }
  void OnPaint(gfx::Canvas* canvas) override {
    views::View::OnPaint(canvas);
    bool first = true;
    for (const views::View* child : children()) {
      if (!child->GetVisible() || child->height() == 0) continue;
      if (!first) canvas->FillRect(gfx::Rect(10, child->y(), std::max(0, width() - 20), 1), kLine);
      first = false;
    }
  }
};
BEGIN_METADATA(SettingsGroup)
END_METADATA

// One row of a group: an optional chip, the title with its subtitle lines under it, and controls at the end.
class SettingsRow : public views::View {
  METADATA_HEADER(SettingsRow, views::View)
 public:
  SettingsRow(bool with_title, const std::u16string& text) {
    layout_ = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(kRowPadding, 10), 10));
    layout_->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    layout_->set_minimum_cross_axis_size(kRowHeight - 2 * kRowPadding);
    if (!with_title) return;
    column_ = AddChildView(std::make_unique<views::View>());
    column_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 1));
    title_ = column_->AddChildView(std::make_unique<views::Label>(text));
    StyleLabel(title_, kText, 0);
    SetFlexView(column_);
  }
  // The view that takes the room the others leave, and wraps its lines there.
  void SetFlexView(views::View* view) {
    layout_->SetFlexForView(view, 1);
    flex_.push_back(view);
  }
  // A box layout asks every child of a row for its height at the row's whole width, so text that wraps in the room the other controls leave is measured too short: the
  // flex views are measured at their own share.
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available_size) const override {
    const gfx::Size base = views::View::CalculatePreferredSize(available_size);
    if (flex_.empty() || !available_size.width().is_bounded()) return base;
    int fixed = 0;
    int shown = 0;
    for (const views::View* child : children()) {
      if (!child->GetVisible()) continue;
      ++shown;
      if (std::ranges::find(flex_, child) == flex_.end()) fixed += child->GetPreferredSize(views::SizeBounds()).width();
    }
    const int room = available_size.width().value() - 20 - fixed - 10 * std::max(0, shown - 1);
    const int share = std::max(0, room / static_cast<int>(flex_.size()));
    int tallest = 0;
    for (const views::View* view : flex_) {
      if (view->GetVisible()) tallest = std::max(tallest, view->GetHeightForWidth(share));
    }
    return gfx::Size(base.width(), std::max(base.height(), tallest + 2 * kRowPadding));
  }
  views::Label* title() const { return title_; }
  views::BoxLayout* layout() const { return layout_; }
  // A line of 11 pt muted text under the title; none for a row that has no title.
  views::Label* AddSubtitle(const std::u16string& text) {
    if (!column_) return nullptr;
    auto* label = column_->AddChildView(std::make_unique<views::Label>(text));
    StyleLabel(label, kMuted, -2);
    return label;
  }
  void AddChip(std::unique_ptr<views::View> chip) { AddChildViewAt(std::move(chip), 0); }
 private:
  raw_ptr<views::BoxLayout> layout_ = nullptr;
  raw_ptr<views::View> column_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
  std::vector<raw_ptr<views::View>> flex_;
};
BEGIN_METADATA(SettingsRow)
END_METADATA

#if BUILDFLAG(IS_MAC)
// The card of a move of the whole library to or from Crescent Cloud. Built once and then changed where it is, so that progress neither flickers nor moves the page,
// and the focus stays on the button it is on. What it says and which buttons show is decided in hosted_move_text.h (CardFor); this only lays it out.
class HostedMoveCard : public SettingsGroup {
  METADATA_HEADER(HostedMoveCard, SettingsGroup)
 public:
  using Button = crescent::hosted_move::Button;
  using Press = base::RepeatingCallback<void(Button)>;

  explicit HostedMoveCard(const Press& press) {
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    head_ = AddChildView(std::make_unique<SettingsRow>(true, std::u16string()));
    status_ = head_->AddSubtitle(std::u16string());
    status_->SetEnabledColor(kText);
    advice_ = head_->AddSubtitle(std::u16string());
    head_->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    views::FocusRing::Install(head_);

    bar_row_ = AddChildView(std::make_unique<SettingsRow>(false, std::u16string()));
    views::View* copying = Column(bar_row_);
    bar_ = copying->AddChildView(std::make_unique<views::ProgressBar>());
    bar_->SetPreferredHeight(4);
    bar_->SetForegroundColor(kAccent);
    bar_->SetBackgroundColor(kButton);
    bar_->GetViewAccessibility().SetName(u"Move progress");
    count_ = Line(copying, kMuted);

    // The new Recovery Kit, as phone sync's card shows one: the code, the download at its end, and the two buttons under them.
    kit_row_ = AddChildView(std::make_unique<SettingsRow>(false, std::u16string()));
    views::View* kit = Column(kit_row_);
    code_ = kit->AddChildView(std::make_unique<views::Label>());
    StyleLabel(code_, kText, 1);
    code_->SetSelectable(true);
    code_->GetViewAccessibility().SetName(u"Recovery Kit");
    Line(kit, kMuted)->SetText(base::UTF8ToUTF16(crescent::hosted_move::kKitText));
    kit_note_ = Line(kit, kText);
    auto* download = kit_row_->AddChildView(std::make_unique<views::ImageButton>(base::BindRepeating(press, Button::kSaveKit)));
    download->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(vector_icons::kDownloadIcon, kText, 18));
    download->SetPreferredSize(gfx::Size(32, 32));
    download->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
    download->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
    const std::u16string save = base::UTF8ToUTF16(crescent::hosted_move::ButtonText(Button::kSaveKit));
    download->GetViewAccessibility().SetName(save);
    download->SetTooltipText(save);
    download->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
    views::FocusRing::Install(download);
    buttons_.push_back({Button::kSaveKit, download});

    kit_buttons_ = AddChildView(std::make_unique<SettingsRow>(true, std::u16string()));
    AddButton(kit_buttons_, Button::kCopyKit, press);
    AddButton(kit_buttons_, Button::kKitSaved, press);
    actions_ = AddChildView(std::make_unique<SettingsRow>(true, std::u16string()));
    for (Button button : {Button::kAccountPage, Button::kRetry, Button::kCancel, Button::kDismiss}) AddButton(actions_, button, press);
  }

  // Changes the card to say this. `kit` is the new Recovery Kit, held in memory only; `note` says how copying or saving it went.
  void Show(const crescent::hosted_move::Card& card, const std::u16string& kit, const std::u16string& note) {
    views::View* const focused = Focused();
    const std::u16string title = base::UTF8ToUTF16(card.title);
    head_->title()->SetText(title);
    GetViewAccessibility().SetName(title);
    SetLine(status_, base::UTF8ToUTF16(card.status));
    head_->GetViewAccessibility().SetName(base::UTF8ToUTF16(card.advice.empty() ? card.status : card.status + " " + card.advice));
    SetLine(advice_, base::UTF8ToUTF16(card.advice));
    bar_row_->SetVisible(card.progress);
    bar_->SetValue(card.fraction);
    SetLine(count_, base::UTF8ToUTF16(card.progress_text));
    kit_row_->SetVisible(card.kit);
    code_->SetText(card.kit ? kit : std::u16string());
    SetLine(kit_note_, card.kit ? note : std::u16string());
    // With no button to hold the focus, the card's first row takes it.
    head_->SetFocusBehavior(card.buttons.empty() ? views::View::FocusBehavior::ALWAYS : views::View::FocusBehavior::NEVER);
    bool kit_actions = false, actions = false;
    for (auto& [button, view] : buttons_) {
      const bool shown = std::ranges::find(card.buttons, button) != card.buttons.end();
      view->SetVisible(shown);
      if (button == Button::kCopyKit || button == Button::kKitSaved) kit_actions |= shown;
      else if (button != Button::kSaveKit) actions |= shown;
    }
    kit_buttons_->SetVisible(kit_actions);
    actions_->SetVisible(actions);
    PreferredSizeChanged();
    // The button that had the focus may be gone with the state it belonged to.
    if (focused && !focused->IsDrawn()) TakeFocus(std::nullopt);
  }

  bool HasFocusWithin() { return Focused() != nullptr; }
  std::optional<Button> FocusedButton() {
    views::View* const focused = Focused();
    for (const auto& [button, view] : buttons_) {
      if (view.get() == focused) return button;
    }
    return std::nullopt;
  }
  // The focus to `wanted` if it is showing, else to the first button that is, else to the card's first row.
  void TakeFocus(std::optional<Button> wanted) {
    views::View* to = nullptr;
    for (const auto& [button, view] : buttons_) {
      if (!view->IsDrawn()) continue;
      if (!to) to = view;
      if (wanted && button == *wanted) {
        to = view;
        break;
      }
    }
    if (!to) to = head_;
    to->RequestFocus();
  }

 private:
  views::View* Focused() {
    views::FocusManager* const manager = GetFocusManager();
    views::View* const focused = manager ? manager->GetFocusedView() : nullptr;
    return focused && Contains(focused) ? focused : nullptr;
  }
  static views::View* Column(SettingsRow* row) {
    auto* column = row->AddChildView(std::make_unique<views::View>());
    column->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 4));
    row->SetFlexView(column);
    return column;
  }
  static views::Label* Line(views::View* column, SkColor color) {
    auto* label = column->AddChildView(std::make_unique<views::Label>());
    StyleLabel(label, color, -2);
    return label;
  }
  static void SetLine(views::Label* label, const std::u16string& text) {
    label->SetText(text);
    label->SetVisible(!text.empty());
  }
  void AddButton(views::View* row, Button button, const Press& press) {
    const std::u16string text = base::UTF8ToUTF16(crescent::hosted_move::ButtonText(button));
    auto* view = row->AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(press, button), text));
    StyleButton(view);
    view->GetViewAccessibility().SetName(text);
    buttons_.push_back({button, view});
  }

  raw_ptr<SettingsRow> head_ = nullptr, bar_row_ = nullptr, kit_row_ = nullptr, kit_buttons_ = nullptr, actions_ = nullptr;
  raw_ptr<views::Label> status_ = nullptr, advice_ = nullptr, count_ = nullptr, code_ = nullptr, kit_note_ = nullptr;
  raw_ptr<views::ProgressBar> bar_ = nullptr;
  std::vector<std::pair<Button, raw_ptr<views::View>>> buttons_;
};
BEGIN_METADATA(HostedMoveCard)
END_METADATA
#endif

// A row that is itself a button: its title, optional text at the end, and a "›" when it leads to another page.
class SettingsNavRow : public views::Button {
  METADATA_HEADER(SettingsNavRow, views::Button)
 public:
  SettingsNavRow(PressedCallback callback, const std::u16string& title, const std::u16string& accessible_name, bool chevron, int height = kRowHeight)
      : views::Button(std::move(callback)) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(kRowPadding, 10), 10));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    layout->set_minimum_cross_axis_size(height - 2 * kRowPadding);
    title_ = AddChildView(std::make_unique<views::Label>(title));
    StyleLabel(title_, kText, 0);
    title_->SetMultiLine(false);
    layout->SetFlexForView(title_, 1);
    if (chevron) {
      auto* image = AddChildView(std::make_unique<views::ImageView>());
      chevron_ = image;
      image->SetImage(ui::ImageModel::FromVectorIcon(kChevronRightIcon, kMuted, 14));
    }
    SetFocusBehavior(FocusBehavior::ALWAYS);
    views::FocusRing::Install(this);
    GetViewAccessibility().SetName(accessible_name);
  }
  void AddLeading(std::unique_ptr<views::View> view) { AddChildViewAt(std::move(view), 0); }
  // Muted text before the "›".
  void SetTrailingText(const std::u16string& text) {
    // Before the "›" (the focus ring is a child too, so the end of the list is not the place).
    const size_t at = chevron_ ? GetIndexOf(chevron_).value() : children().size();
    auto* label = AddChildViewAt(std::make_unique<views::Label>(text), at);
    StyleLabel(label, kMuted, 0);
    label->SetMultiLine(false);
  }
 private:
  raw_ptr<views::ImageView> chevron_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
};
BEGIN_METADATA(SettingsNavRow)
END_METADATA

// A pop-up value: the chosen text with "⌃⌄" at the end of its row, no box; it opens a menu of the choices. A pop-up button to the keyboard and to screen readers.
class PopupValue : public views::Button, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(PopupValue, views::Button)
 public:
  using Chosen = base::RepeatingCallback<void(size_t)>;
  PopupValue(const std::u16string& name, std::vector<std::u16string> items, std::optional<size_t> selected, Chosen chosen)
      : views::Button(base::BindRepeating(&PopupValue::Open, base::Unretained(this))),
        items_(std::move(items)), selected_(selected), chosen_(std::move(chosen)), menu_(this) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(4, 0), 2));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    label_ = AddChildView(std::make_unique<views::Label>());
    StyleLabel(label_, kText, 0);
    label_->SetMultiLine(false);
    image_ = AddChildView(std::make_unique<views::ImageView>());
    image_->SetImage(ui::ImageModel::FromVectorIcon(kUnfoldMoreIcon, kMuted, 14));
    for (size_t i = 0; i < items_.size(); ++i) menu_.AddCheckItem(static_cast<int>(i) + 1, items_[i]);
    SetFocusBehavior(FocusBehavior::ALWAYS);
    views::FocusRing::Install(this);
    auto& accessibility = GetViewAccessibility();
    accessibility.SetName(name);
    accessibility.SetRole(ax::mojom::Role::kPopUpButton);
    ShowSelected();
  }
  void SetEnabledLook(bool enabled) {
    SetEnabled(enabled);
    label_->SetEnabledColor(enabled ? kText : kMuted);
  }
  bool IsCommandIdChecked(int command) const override { return selected_ && static_cast<int>(*selected_) + 1 == command; }
  void ExecuteCommand(int command, int) override {
    const size_t index = static_cast<size_t>(command - 1);
    if (index >= items_.size()) return;
    selected_ = index;
    ShowSelected();
    if (chosen_) chosen_.Run(index);
  }
 private:
  void ShowSelected() {
    const std::u16string text = selected_ && *selected_ < items_.size() ? items_[*selected_] : std::u16string();
    label_->SetText(text);
    GetViewAccessibility().SetValue(text);
  }
  void Open() {
    if (!GetWidget() || !GetEnabled()) return;
    runner_.reset();
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::HAS_MNEMONICS);
    runner_->RunMenuAt(GetWidget(), nullptr, GetBoundsInScreen(), views::MenuAnchorPosition::kTopRight, ui::mojom::MenuSourceType::kMouse);
  }
  std::vector<std::u16string> items_;
  std::optional<size_t> selected_;
  Chosen chosen_;
  raw_ptr<views::Label> label_ = nullptr;
  raw_ptr<views::ImageView> image_ = nullptr;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
};
BEGIN_METADATA(PopupValue)
END_METADATA

// One icon of the shared app icon set (branding/app-icons) in the App icon grid: its picture, its name under it, and an accent ring when it
// is the one in use. A radio button to the keyboard and to screen readers; its meaning is its description.
class AppIconTile : public views::Button {
  METADATA_HEADER(AppIconTile, views::Button)
 public:
  static constexpr int kPicture = 42;
  AppIconTile(PressedCallback callback, std::u16string_view name, std::u16string_view meaning,
              const gfx::ImageSkia& picture, bool selected)
      : views::Button(std::move(callback)) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(2), 4));
    layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    auto* image = AddChildView(std::make_unique<views::ImageView>());
    image->SetImage(ui::ImageModel::FromImageSkia(picture));
    image->SetImageSize(gfx::Size(kPicture, kPicture));
    auto* label = AddChildView(std::make_unique<views::Label>(std::u16string(name)));
    label->SetSubpixelRenderingEnabled(false);
    label->SetEnabledColor(selected ? kText : kMuted);
    label->SetFontList(label->font_list().DeriveWithSizeDelta(-1));
    // The ring is always 2 px wide, so choosing an icon never moves the others.
    SetBorder(selected ? views::CreateRoundedRectBorder(2, 8, kAccent) : views::CreateEmptyBorder(gfx::Insets(2)));
    SetPreferredSize(gfx::Size(84, 72));
    SetFocusBehavior(FocusBehavior::ALWAYS);
    views::FocusRing::Install(this);
    auto& accessibility = GetViewAccessibility();
    accessibility.SetName(std::u16string(name));
    accessibility.SetDescription(std::u16string(meaning));
    accessibility.SetRole(ax::mojom::Role::kRadioButton);
    accessibility.SetCheckedState(selected ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
  }
};
BEGIN_METADATA(AppIconTile)
END_METADATA

// A VPN provider's logo, `logo` px at most on either side, on a square chip `chip` px wide: light behind a real logo, so a dark mark stays visible,
// and a neutral globe for a provider with no logo ("other", or none set up).
std::unique_ptr<views::View> MakeVpnLogoChip(std::string_view provider, int chip, int logo) {
  auto view = std::make_unique<views::View>();
  auto* layout = view->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
  layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  view->SetPreferredSize(gfx::Size(chip, chip));
  auto* image = view->AddChildView(std::make_unique<views::ImageView>());
  const gfx::ImageSkia picture = VpnProviderLogo(provider);
  if (picture.isNull()) {
    view->SetBackground(views::CreateRoundedRectBackground(kLine, chip / 4));
    image->SetImage(ui::ImageModel::FromVectorIcon(vector_icons::kGlobeIcon, kMuted, logo * 3 / 4));
  } else {
    view->SetBackground(views::CreateRoundedRectBackground(kLogoChip, chip / 4));
    image->SetImage(ui::ImageModel::FromImageSkia(picture));
    // Keep the logo's proportions (NetBird's mark is wider than tall).
    const int longest = std::max(picture.width(), picture.height());
    image->SetImageSize(gfx::Size(picture.width() * logo / longest, picture.height() * logo / longest));
  }
  return view;
}

// One VPN provider of Settings > Account > Away from home: its logo on a light chip, its short name under it, and an accent ring when it is the one
// saved or being set up. A radio button to the keyboard and to screen readers, like AppIconTile.
class VpnProviderTile : public views::Button {
  METADATA_HEADER(VpnProviderTile, views::Button)
 public:
  VpnProviderTile(PressedCallback callback, std::string_view provider, std::u16string_view name, bool selected)
      : views::Button(std::move(callback)) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(2), 4));
    layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    AddChildView(MakeVpnLogoChip(provider, 36, 28));
    auto* label = AddChildView(std::make_unique<views::Label>(std::u16string(name)));
    label->SetSubpixelRenderingEnabled(false);
    label->SetEnabledColor(selected ? kText : kMuted);
    label->SetFontList(label->font_list().DeriveWithSizeDelta(-1));
    // The ring is always 2 px wide, so choosing a provider never moves the others.
    SetBorder(selected ? views::CreateRoundedRectBorder(2, 8, kAccent) : views::CreateEmptyBorder(gfx::Insets(2)));
    SetPreferredSize(gfx::Size(76, 70));
    SetFocusBehavior(FocusBehavior::ALWAYS);
    views::FocusRing::Install(this);
    auto& accessibility = GetViewAccessibility();
    accessibility.SetName(std::u16string(name));
    accessibility.SetRole(ax::mojom::Role::kRadioButton);
    accessibility.SetCheckedState(selected ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
  }
};
BEGIN_METADATA(VpnProviderTile)
END_METADATA

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kProfileNameField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kDocumentURLField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kDocumentURLError);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kResetChangesField);
#if !BUILDFLAG(IS_WIN)
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kConfigChangesField);
#endif
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kRouteMatchField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kRoutePatternField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kRouteSpaceField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kRouteError);
class DocumentURLDelegate : public ui::DialogModelDelegate {
 public:
  explicit DocumentURLDelegate(BrowserWindowInterface* browser) : browser_(browser->GetWeakPtr()) {}
  bool Accept() {
    if (!browser_) return true;
    const GURL url(base::UTF16ToUTF8(dialog_model()->GetTextfieldByUniqueId(kDocumentURLField)->text()));
    auto* prefs = browser_->GetProfile()->GetPrefs();
    if (!IsDocumentCreationURL(url) || !WritableSetting(prefs, kConfluenceCreateURL, base::Value::Type::STRING)) {
      dialog_model()->SetVisible(kDocumentURLError, true);
      return false;
    }
    prefs->SetString(kConfluenceCreateURL, url.spec());
    return true;
  }
 private:
  base::WeakPtr<BrowserWindowInterface> browser_;
};
// Settings › Links › Add Rule…: a link routing rule (crescent/link_routing.h)
// appended to the Profile's list.
class AddLinkRouteDelegate : public ui::DialogModelDelegate {
 public:
  AddLinkRouteDelegate(BrowserWindowInterface* browser, std::vector<std::string> spaces)
      : browser_(browser->GetWeakPtr()), spaces_(std::move(spaces)) {}
  bool Accept() {
    if (!browser_) return true;
    auto* prefs = browser_->GetProfile()->GetPrefs();
    const LinkRouteMatch match = dialog_model()->GetComboboxByUniqueId(kRouteMatchField)->selected_index() == 1
                                     ? LinkRouteMatch::kSite
                                     : LinkRouteMatch::kContains;
    const auto pattern =
        NormalizeRoutePattern(match, dialog_model()->GetTextfieldByUniqueId(kRoutePatternField)->text());
    const size_t space = dialog_model()->GetComboboxByUniqueId(kRouteSpaceField)->selected_index();
    auto routes = ReadLinkRoutes(prefs->GetList(kLinkRoutesPref));
    if (!pattern || space >= spaces_.size() || routes.size() >= kMaxLinkRoutes ||
        !WritableSetting(prefs, kLinkRoutesPref, base::Value::Type::LIST)) {
      dialog_model()->SetVisible(kRouteError, true);
      return false;
    }
    routes.push_back({match, *pattern, spaces_[space]});
    prefs->SetList(kLinkRoutesPref, WriteLinkRoutes(routes));
    return true;
  }
 private:
  base::WeakPtr<BrowserWindowInterface> browser_;
  const std::vector<std::string> spaces_;
};
#if !BUILDFLAG(IS_WIN)
// Settings > Advanced > Secrets: Add… (`name` empty: it is asked for) and Replace…. Only the shape of what was typed is checked here; the service (secrets_service.h) saves it
// after the dialog has closed, and the card says what came of it.
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSecretNameField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSecretNameError);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSecretTakenError);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSecretValueField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSecretValueError);
class SecretDelegate : public ui::DialogModelDelegate {
 public:
  using Save = base::RepeatingCallback<void(const std::string& name, std::string value)>;
  SecretDelegate(std::string name, std::vector<std::string> set, Save save) : name_(std::move(name)), set_(std::move(set)), save_(std::move(save)) {}
  // The dialog owns it, and it is there while the person can press Save.
  void SetValueField(views::Textfield* field) { value_.SetView(field); }
  bool Accept() {
    std::string name = name_;
    bool bad_name = false;
    bool taken = false;
    if (name_.empty()) {
      name = base::UTF16ToUTF8(base::TrimWhitespace(dialog_model()->GetTextfieldByUniqueId(kSecretNameField)->text(), base::TRIM_ALL));
      bad_name = !config::IsSecretName(name);
      taken = !bad_name && std::ranges::find(set_, name) != set_.end();
      dialog_model()->SetVisible(kSecretNameError, bad_name);
      dialog_model()->SetVisible(kSecretTakenError, taken);
    }
    const auto* field = static_cast<const views::Textfield*>(value_.view());
    std::string value = field ? base::UTF16ToUTF8(field->GetText()) : std::string();
    const bool bad_value = !config::SecretValueProblem(value).empty();
    dialog_model()->SetVisible(kSecretValueError, bad_value);
    if (bad_name || taken || bad_value) {
      config::WipeText(&value);
      return false;
    }
    save_.Run(name, std::move(value));
    return true;
  }

 private:
  const std::string name_;
  const std::vector<std::string> set_;
  const Save save_;
  views::ViewTracker value_;
};
#endif
class RenameProfileDelegate : public ui::DialogModelDelegate {
 public:
  RenameProfileDelegate(BrowserWindowInterface* browser, base::RepeatingClosure changed)
      : browser_(browser->GetWeakPtr()), changed_(std::move(changed)) {}
  bool Accept() {
    if (!browser_) return true;
    if (!SetProfileDisplayName(browser_->GetProfile()->GetPrefs(), prefs::kProfileName,
        prefs::kProfileUsingDefaultName,
        dialog_model()->GetTextfieldByUniqueId(kProfileNameField)->text())) return false;
    auto* profile = browser_->GetProfile();
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
        [profile](BrowserWindowInterface* window) {
          if (window->GetProfile() != profile) return true;
          if (auto* view = BrowserView::GetBrowserViewForBrowser(window);
              view && view->GetWidget()) {
            view->UpdateTitleBar();
            // The visible page title may be unchanged in every open window.
            view->GetWidget()->GetRootView()->GetViewAccessibility().SetName(
                view->GetAccessibleWindowTitle());
          }
          return true;
        });
    changed_.Run();
    return true;
  }
 private:
  base::WeakPtr<BrowserWindowInterface> browser_;
  base::RepeatingClosure changed_;
};
// The editor keeps a draft until Save, which writes keybindings.toml (SaveKeybindings, crescent/settings_shortcuts.h). The file is read again for the write,
// so a draft made stale by an editor or a second window is checked against what is there.
class ShortcutEditor : public views::View,
                       public views::TextfieldController {
  METADATA_HEADER(ShortcutEditor, views::View)
 public:
  ShortcutEditor(BrowserWindowInterface* browser, int command,
      std::u16string title, std::optional<ui::Accelerator> binding,
      views::DialogDelegate* dialog, views::Widget* owner)
      : browser_(browser->GetWeakPtr()), command_(command), dialog_(dialog), owner_(owner->GetWeakPtr()) {
    dialog_->SetTitle(u"Edit shortcut: " + title);
    dialog_->SetModalType(ui::mojom::ModalType::kWindow);
    dialog_->SetButtons(0);  // Cancel and Save are in the sheet's own button row, in the look of Settings
    dialog_->RegisterWindowClosingCallback(base::BindOnce(
        &ShortcutEditor::StopRecording, weak_.GetWeakPtr()));
    SetBackground(views::CreateSolidBackground(kSurface));
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(4, 20, 20, 20), 12));
    layout->set_minimum_cross_axis_size(540);
    auto* scope = AddChildView(std::make_unique<views::Label>(
        u"Applies to browser windows in every Profile on this computer."));
    StyleLabel(scope, kMuted, -1);
    scope->SetMaximumWidth(540);
    auto* box = AddChildView(std::make_unique<SettingsGroup>());
    auto* field_row = new SettingsRow(false, std::u16string());
    box->AddChildView(field_row);
    field_ = field_row->AddChildView(std::make_unique<views::Textfield>());
    field_row->SetFlexView(field_);
    field_->GetViewAccessibility().SetName(u"Shortcut combination");
#if BUILDFLAG(IS_WIN)
    field_->SetPlaceholderText(u"For example, Ctrl+Shift+Y or Alt+Shift+Y");
#else
    field_->SetPlaceholderText(u"For example, Cmd+Shift+Y or Ctrl+Shift+Y");
#endif
    if (binding) field_->SetText(FormatShortcut(*binding));
    initial_binding_ = binding;
    initial_text_ = std::u16string(field_->GetText());
    cannot_save_ = KeybindingsCannotSave(ConfigService::Get());
    field_->set_controller(this);
    dialog_->SetInitiallyFocusedView(field_);
    // Return saves, as the sheet's own OK button did; not while recording (Save is disabled then).
    AddAccelerator(ui::Accelerator(ui::VKEY_RETURN, ui::EF_NONE));
    auto* actions = new SettingsRow(false, std::u16string());
    box->AddChildView(actions);
    auto add_button = [&](const std::u16string& text, base::RepeatingClosure action) {
      auto* button = actions->AddChildView(std::make_unique<views::LabelButton>(std::move(action), text));
      StyleButton(button);
      button->GetViewAccessibility().SetName(text);
      return button;
    };
    record_ = add_button(u"Record", base::BindRepeating(&ShortcutEditor::Record, weak_.GetWeakPtr()));
    add_button(u"Clear", base::BindRepeating([](base::WeakPtr<ShortcutEditor> editor) {
      if (!editor) return;
      editor->StopRecording();
      editor->field_->SetText(u"");
      editor->status_->SetText(u"Save to leave this command unassigned.");
    }, weak_.GetWeakPtr()));
    auto* reset = add_button(u"Reset This Shortcut", base::BindRepeating(&ShortcutEditor::Reset, weak_.GetWeakPtr()));
    reset->SetEnabled(cannot_save_.empty());
    auto* priority_row = new SettingsRow(true, u"When a website also uses it");
    box->AddChildView(priority_row);
    // The priority configured for the key shown, not what this window does with it now (in full screen, say): Save may write it.
    priority_index_ = static_cast<size_t>(ShortcutEditorPriority(g_browser_process->local_state(), command, binding));
    initial_priority_ = priority_index_;
    auto* priority = priority_row->AddChildView(std::make_unique<PopupValue>(
        u"When a website also uses this shortcut",
        std::vector<std::u16string>{u"Browser first", u"Use both (press again for the browser)", u"Website first"},
        priority_index_,
        base::BindRepeating([](base::WeakPtr<ShortcutEditor> editor, size_t index) {
          if (editor) editor->priority_index_ = index;
        }, weak_.GetWeakPtr())));
    (void)priority;
    status_ = AddChildView(std::make_unique<views::Label>(
        cannot_save_.empty() ? u"With Use both, the website gets the key first. If it keeps it, press the shortcut again within 2 seconds."
                             : base::UTF8ToUTF16(cannot_save_)));
    status_->SetMultiLine(true);
    StyleLabel(status_, kMuted, -1);
    status_->SetMaximumWidth(540);
    auto* buttons = AddChildView(std::make_unique<views::View>());
    auto* buttons_layout = buttons->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(4, 0, 0, 0), 8));
    buttons_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
    auto* cancel = buttons->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating([](base::WeakPtr<ShortcutEditor> editor) {
          if (editor && editor->GetWidget()) editor->GetWidget()->Close();
        }, weak_.GetWeakPtr()), u"Cancel"));
    StyleButton(cancel);
    cancel->GetViewAccessibility().SetName(u"Cancel");
    save_ = buttons->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating([](base::WeakPtr<ShortcutEditor> editor) {
          if (editor && editor->Save() && editor->GetWidget()) editor->GetWidget()->Close();
        }, weak_.GetWeakPtr()), u"Save"));
    StyleAccentButton(save_);
    save_->GetViewAccessibility().SetName(u"Save");
    save_->SetEnabled(cannot_save_.empty());
  }
  bool AcceleratorPressed(const ui::Accelerator& accelerator) override {
    if (accelerator.key_code() != ui::VKEY_RETURN) return false;
    if (save_ && save_->GetEnabled() && Save() && GetWidget()) GetWidget()->Close();
    return true;
  }
  ~ShortcutEditor() override {
    StopRecording();
    field_->set_controller(nullptr);
  }

 private:
  // True when the sheet can close at once: there is nothing to save. Else the write's answer closes it, or says why not.
  bool Save() {
    StopRecording();
    if (!browser_) return true;
    if (saving_ || !cannot_save_.empty()) return false;
    const auto id = CommandStringId(command_);
    if (!id) return true;
    ShortcutDraft draft;
    draft.recorded = recorded_;
    draft.text = std::u16string(field_->GetText());
    draft.initial_text = initial_text_;
    draft.initial_binding = initial_binding_;
    draft.priority = static_cast<config::CommandPriority>(priority_index_);
    draft.initial_priority = static_cast<config::CommandPriority>(initial_priority_);
    bool invalid = false;
    auto change = ShortcutDraftChange(std::string(*id), draft, &invalid);
    if (invalid) {
#if BUILDFLAG(IS_MAC)
      status_->SetText(u"Use Command or Control with a key, or a function key. This combination is invalid or reserved.");
#else
      status_->SetText(u"Use Ctrl or Alt with a key, or a function key. This combination is invalid or reserved.");
#endif
      return false;
    }
    if (!change) return true;
    Send(std::move(*change));
    return false;
  }
  void Reset() {
    StopRecording();
    const auto id = CommandStringId(command_);
    if (!browser_ || saving_ || !id) return;
    config::KeybindingsChange change;
    change.kind = config::KeybindingsChange::Kind::kReset;
    change.id = std::string(*id);
    Send(std::move(change));
  }
  void Send(config::KeybindingsChange change) {
    saving_ = true;
    save_->SetEnabled(false);
    SaveKeybindings(ConfigService::Get(), g_browser_process->local_state(), std::move(change), GetPlatformShortcutDefaults(),
        base::BindOnce(&ShortcutEditor::Saved, weak_.GetWeakPtr()));
  }
  void Saved(config::KeybindingsSaved result) {
    saving_ = false;
    save_->SetEnabled(!recording_);
    const std::u16string text = DescribeKeybindingsResult(result);
    if (result.ok && text.empty()) {
      if (GetWidget()) GetWidget()->Close();
      return;
    }
    status_->SetText(text);
  }
  void Record() {
    if (recording_) {
      StopRecording();
      status_->SetText(u"Recording canceled. Your draft is unchanged.");
      return;
    }
    recording_ = true;
    ++capture_generation_;
    suspended_ = GetFocusManager()->shortcut_handling_suspended();
    GetFocusManager()->ClearFocus();
    GetFocusManager()->set_shortcut_handling_suspended(true);
    record_->SetText(u"Stop Recording");
    save_->SetEnabled(false);
    status_->SetText(u"Press keys, then release. Escape cancels recording.");
#if BUILDFLAG(IS_MAC)
    std::vector<views::Widget*> windows{GetWidget()};
    if (owner_) windows.push_back(owner_.get());
    if (browser_) {
      if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_.get()))
        windows.push_back(view->GetWidget());
    }
    capture_ = CaptureMacShortcut(windows, base::BindRepeating(
        &ShortcutEditor::QueueCaptured, weak_.GetWeakPtr()));
#endif
    field_->RequestFocus();
  }
  void StopRecording() {
    if (!recording_) return;
    recording_ = false;
    ++capture_generation_;
    capture_pending_ = false;
    pending_.reset();
    capture_.reset();
    if (auto* manager = GetFocusManager())
      manager->set_shortcut_handling_suspended(suspended_);
    record_->SetText(u"Record");
    save_->SetEnabled(cannot_save_.empty() && !saving_);
  }
  void QueueCaptured(std::optional<ui::Accelerator> key) {
    if (capture_pending_) return;
    capture_pending_ = true;
    // Complete after native text-input dispatch has unwound. Updating the
    // dialog/default button from the key-up callback can invalidate its focus.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<ShortcutEditor> editor,
                         uint64_t generation, std::optional<ui::Accelerator> captured) {
          if (editor && editor->capture_generation_ == generation)
            editor->Captured(captured);
        }, weak_.GetWeakPtr(), capture_generation_, key));
  }
  void Captured(std::optional<ui::Accelerator> key) {
    if (!recording_ || !capture_pending_) return;
    StopRecording();
    if (!key) {
      status_->SetText(u"Recording canceled. Your draft is unchanged.");
    } else if (!IsSafeShortcut(*key)) {
      status_->SetText(u"This combination is invalid or reserved. Record another shortcut.");
    } else {
      field_->SetText(FormatShortcut(*key));
      recorded_ = true;
      status_->SetText(u"Shortcut recorded. Save to apply it.");
    }
  }
  bool HandleKeyEvent(views::Textfield*, const ui::KeyEvent& event) override {
    if (!recording_) return false;
    if (capture_pending_) return true;
    if (event.type() == ui::EventType::kKeyPressed &&
        event.key_code() == ui::VKEY_ESCAPE &&
        ui::Accelerator(event).modifiers() == 0) {
      QueueCaptured(std::nullopt);
      return true;
    }
    if (event.key_code() == ui::VKEY_SHIFT || event.key_code() == ui::VKEY_CONTROL ||
        event.key_code() == ui::VKEY_MENU || event.key_code() == ui::VKEY_LWIN ||
        event.key_code() == ui::VKEY_RWIN) return true;
    if (event.type() == ui::EventType::kKeyPressed && !pending_)
      pending_ = ui::Accelerator(event);
    if (event.type() == ui::EventType::kKeyReleased && pending_ &&
        event.key_code() == pending_->key_code()) {
      const auto key = *pending_;
      QueueCaptured(key.key_code() == ui::VKEY_ESCAPE && key.modifiers() == 0
          ? std::nullopt : std::make_optional(key));
    }
    return true;
  }
  base::WeakPtr<BrowserWindowInterface> browser_;
  const int command_;
  raw_ptr<views::DialogDelegate> dialog_;
  raw_ptr<views::Textfield> field_ = nullptr;
  raw_ptr<views::LabelButton> record_ = nullptr;
  size_t priority_index_ = 0;
  raw_ptr<views::LabelButton> save_ = nullptr;
  raw_ptr<views::Label> status_ = nullptr;
  bool recording_ = false;
  bool capture_pending_ = false;
  uint64_t capture_generation_ = 0;
  bool suspended_ = false;
  std::optional<ui::Accelerator> pending_;
  std::optional<ui::Accelerator> initial_binding_;
  std::u16string initial_text_;
  size_t initial_priority_ = 0;
  std::string cannot_save_;
  bool saving_ = false;
  bool recorded_ = false;
  base::WeakPtr<views::Widget> owner_;
  std::unique_ptr<ShortcutKeyCapture> capture_;
  base::WeakPtrFactory<ShortcutEditor> weak_{this};
};
BEGIN_METADATA(ShortcutEditor)
END_METADATA

class ShortcutMoreButton : public views::LabelButton, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(ShortcutMoreButton, views::LabelButton)
 public:
  explicit ShortcutMoreButton(BrowserWindowInterface* browser)
      : views::LabelButton(base::BindRepeating(&ShortcutMoreButton::Open, base::Unretained(this)), u"⋯"),
        browser_(browser->GetWeakPtr()), menu_(this) {
    SetTextSubpixelRenderingEnabled(false);
    GetViewAccessibility().SetName(u"More shortcut options");
    SetTooltipText(u"More shortcut options");
    menu_.AddItem(1, u"Extension Shortcuts…");
  }
  bool IsCommandIdEnabled(int command) const override {
    return command == 1 && browser_ && !browser_->GetProfile()->IsOffTheRecord();
  }
  void ExecuteCommand(int command, int) override {
    if (!IsCommandIdEnabled(command)) return;
    NavigateParams params(browser_.get(), GURL("chrome://extensions/shortcuts"), ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
    params.disposition = WindowOpenDisposition::kNewForegroundTab;
    params.window_action = NavigateParams::WindowAction::kShowWindow;
    Navigate(&params);
  }
 private:
  void Open() {
    if (!browser_ || !GetWidget()) return;
    runner_.reset();
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::HAS_MNEMONICS);
    runner_->RunMenuAt(GetWidget(), nullptr, GetBoundsInScreen(), views::MenuAnchorPosition::kTopRight,
                      ui::mojom::MenuSourceType::kMouse);
  }
  base::WeakPtr<BrowserWindowInterface> browser_;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
};
BEGIN_METADATA(ShortcutMoreButton)
END_METADATA

// The Profile's Crescent export as Settings > Advanced > Export Crescent Data writes it (also used, with no dialog, to save a Profile's own library before a joined Mac merges it into the Hub's:
// mac_sync.cc, through BuildCrescentExportText below). The caller has checked that the Spaces read (SettingsSpaceCount) and that the Archive is loaded (ArchiveReady).
base::DictValue BuildExportData(BrowserWindowInterface* browser) {
  PrefService* prefs = browser->GetProfile()->GetPrefs();
    base::DictValue data;
    // v2 adds the export id, Favorites and the theme; the import sheet's
    // Crescent source reads v1 and v2 (crescent/crescent_export.h).
    data.Set("schema", kCrescentExportSchema);
    data.Set("exportId", EnsureExportId(prefs));
    data.Set("profileName", prefs->GetString(prefs::kProfileName));
    data.Set("organization", ExportOrganizationSettings(prefs));
    data.Set("appearance", ExportAppearance(prefs));
    base::ListValue windows;
    const auto* profile = browser->GetProfile();
    std::set<std::string> live;  // tabs open now, by id
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      if (window->GetProfile() != profile) return true;
      base::ListValue tabs;
      for (auto* tab : *window->GetTabStripModel()) {
        auto* contents = tab->GetContents();
        live.insert(TabArchiveIdentity(contents));
        const auto saved = SavedURL(contents);
        const auto raw = tab->IsPinned() && saved.is_valid() ? saved : contents->GetLastCommittedURL();
        if (!raw.is_valid() || (!raw.SchemeIsHTTPOrHTTPS() && !raw.SchemeIsFile())) continue;
        base::DictValue item;
        item.Set("url", DisplaySpec(raw));
        item.Set("title", base::UTF16ToUTF8(contents->GetTitle()));
        item.Set("pinned", tab->IsPinned());
        // A stable id, so a newer export's pages pair with an earlier import's.
        item.Set("id", TabArchiveIdentity(contents));
        if (tab->IsPinned()) item.Set("favorite", IsFavorite(contents));
        item.Set("space", SpaceForTab(window, tab));
        item.Set("folder", TabFolder(contents));
        item.Set("pinName", base::UTF16ToUTF8(PinName(contents)));
        item.Set("pinEmoji", base::UTF16ToUTF8(PinEmoji(contents)));
        if (const auto split = tab->GetSplit()) {
          item.Set("split", split->ToString());
          auto* visual = window->GetTabStripModel()->GetSplitData(*split)->visual_data();
          item.Set("splitLayout", static_cast<int>(visual->split_layout()));
          item.Set("splitRatio", visual->split_ratio());
        }
        tabs.Append(std::move(item));
      }
      base::DictValue record;
      record.Set("activeSpace", ActiveSpace(window)); record.Set("tabs", std::move(tabs));
      windows.Append(std::move(record));
      return true;
    });
    // The Archive: closed pages for each Space, ours and any an import
    // brought that haven't been restored (crescent/archive_export.h).
    data.Set("archive", ArchiveListToValue(ArchiveRecords(browser)));
    // Pins an import hasn't created yet (their Space hasn't been opened)
    // aren't tabs; list them too, so neither export misses them.
    // Built only when some are waiting (a large library is costly to read).
    if (const auto& library = prefs->GetDict(kImportedLibraryPref);
        !PendingImportedPins(library, {}, live).empty()) {
      auto organization = BuildImportedOrganization(library);
      const auto index = IndexSidebarFolders(prefs->GetDict(kSidebarFoldersPref));
      std::erase_if(organization.tab_folder, [&](const auto& entry) { return !index.contains(entry.second); });
      // A pinned split view not made yet: its panes go out as a split.
      std::map<std::string, std::pair<std::string, ImportedSplitState>> split_of;  // pane -> (split id, split)
      for (const auto& [id, split] : ImportedPinnedSplits(library))
        for (const auto& pane : split.tabs) split_of.emplace(pane, std::make_pair(id, split));
      base::ListValue pending;
      for (const auto& pin : PendingImportedPins(library, organization.tab_folder, live)) {
        const GURL url(pin.url);
        if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) continue;
        pending.Append(base::DictValue()
                           .Set("id", pin.id)
                           .Set("url", DisplaySpec(url))
                           .Set("title", pin.title)
                           .Set("pinned", true)
                           .Set("favorite", pin.favorite)
                           .Set("space", pin.space_id)
                           .Set("folder", pin.folder_id)
                           .Set("pinName", pin.custom_name)
                           .Set("pinEmoji", pin.emoji));
        if (const auto it = split_of.find(pin.id); it != split_of.end()) {
          auto& item = pending.back().GetDict();
          item.Set("split", it->second.first);
          item.Set("splitLayout", it->second.second.stacked ? 1 : 0);
          item.Set("splitRatio", it->second.second.ratio);
        }
      }
      if (!pending.empty()) windows.Append(base::DictValue().Set("activeSpace", "").Set("tabs", std::move(pending)));
    }
    data.Set("windows", std::move(windows));
    data.Set("contents", "Profile organization, theme and open tabs. Cookies, site storage, passwords, extension secrets and account credentials are excluded. Import it in Settings > Profiles > Import from Browser..., source Crescent.");
  return data;
}

// What a reset changed. The diff is columns of text, so its box has a fixed-width face (the first of these the computer has; nothing else uses it).
constexpr const char* kDiffFontFamilies[] = {"Menlo", "Consolas", "DejaVu Sans Mono", "monospace"};
// Drawn text is cut off after 10,000 characters (gfx::RenderText), so the diff is shown as pieces of whole lines shorter than that.
constexpr size_t kDiffPieceCharacters = 8000;
constexpr int kDiffWidth = 560;
constexpr int kDiffHeight = 300;

// `text` in a box with Crescent's scroll bar: it scrolls with the wheel and, when focused, the arrow and page keys.
std::unique_ptr<views::ScrollView> DialogTextBox(std::unique_ptr<views::View> text) {
  auto scroll = std::make_unique<views::ScrollView>();
  crescent::UseSubtleScrollBars(scroll.get());
  scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
  scroll->SetContents(std::move(text));
  scroll->SetBackgroundColor(kLine);  // a box set apart from the dialog, as the text field it replaced was
  scroll->SetPreferredSize(gfx::Size(kDiffWidth, kDiffHeight));
  scroll->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
  views::FocusRing::Install(scroll.get());
  scroll->GetViewAccessibility().SetName(u"Changes");
  return scroll;
}

// The unified diff in such a box; its text can be selected.
std::unique_ptr<views::ScrollView> DiffBox(const std::u16string& diff) {
  const gfx::FontList font(std::vector<std::string>(std::begin(kDiffFontFamilies), std::end(kDiffFontFamilies)), gfx::Font::NORMAL, 12,
                           gfx::Font::Weight::NORMAL);
  auto text = std::make_unique<views::View>();
  text->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(6, 8)));
  for (size_t begin = 0; begin < diff.size();) {
    size_t end = diff.size();
    if (end - begin > kDiffPieceCharacters) {
      const size_t line_end = diff.rfind(u'\n', begin + kDiffPieceCharacters);
      if (line_end != std::u16string::npos && line_end > begin) {
        end = line_end + 1;
      } else if (const size_t next = diff.find(u'\n', begin); next != std::u16string::npos) {
        end = next + 1;  // one very long line is a piece of its own
      }
    }
    std::u16string piece = diff.substr(begin, end - begin);
    if (!piece.empty() && piece.back() == u'\n') piece.pop_back();
    begin = end;
    auto* label = text->AddChildView(std::make_unique<views::Label>(piece));
    label->SetFontList(font);
    label->SetMultiLine(true);
    label->SetAllowCharacterBreak(true);
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    // Narrower than the box by its insets and the scroll bar, so a line wraps where it is measured; a label measured wider than it is drawn
    // centres its taller text and cuts off the top.
    label->SetMaximumWidth(kDiffWidth - 48);
    label->SetVerticalAlignment(gfx::ALIGN_TOP);
    label->SetSelectable(true);
  }
  return DialogTextBox(std::move(text));
}

#if !BUILDFLAG(IS_WIN)
// Changes of the config folder in such a box (native/core/config/history_page.h): for each file its name, what is to know of it, and its lines. The texts are plain already: every
// character that shows nothing is written out, and no piece is longer than a label draws. `running` stands apart, below a sentence of its own: what of an undo can run something.
std::unique_ptr<views::ScrollView> ConfigChangesBox(const std::vector<config::HistoryBlock>& plain, const std::vector<config::HistoryBlock>& running) {
  const gfx::FontList code(std::vector<std::string>(std::begin(kDiffFontFamilies), std::end(kDiffFontFamilies)), gfx::Font::NORMAL, 12, gfx::Font::Weight::NORMAL);
  auto text = std::make_unique<views::View>();
  text->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(6, 8)));
  views::View* const lines = text.get();
  const auto line = [&](const std::string& said, int above) {
    auto* label = lines->AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(said)));
    label->SetMultiLine(true);
    label->SetAllowCharacterBreak(true);
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    label->SetVerticalAlignment(gfx::ALIGN_TOP);
    label->SetMaximumWidth(kDiffWidth - 48);  // as DiffBox
    label->SetSelectable(true);
    if (above > 0) label->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(above, 0, 0, 0)));
    return label;
  };
  const auto strong = [&](const std::string& said, int above) {
    auto* label = line(said, above);
    label->SetFontList(label->font_list().DeriveWithWeight(gfx::Font::Weight::BOLD));
  };
  const auto block = [&](const config::HistoryBlock& file) {
    if (!file.heading.empty()) strong(file.heading, 10);
    if (!file.warning.empty()) line(file.warning, 2);
    if (!file.note.empty()) line(file.note, 2);
    for (size_t i = 0; i < file.pieces.size(); ++i) line(file.pieces[i], i == 0 ? 4 : 0)->SetFontList(code);
  };
  for (const config::HistoryBlock& file : plain) block(file);
  if (!running.empty()) strong("These files can run something. Read them before you agree.", 18);
  for (const config::HistoryBlock& file : running) block(file);
  return DialogTextBox(std::move(text));
}
#endif

// A section header above a group (less room above the first on a page), and a footnote under one.
void StylePageHeader(views::Label* label, bool first) {
  StyleLabel(label, kText, 0);
  label->SetFontList(label->font_list().DeriveWithWeight(gfx::Font::Weight::BOLD));
  label->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(first ? 4 : 22, 10, 8, 10)));
}
void StylePageFootnote(views::Label* label) {
  StyleLabel(label, kMuted, -2);
  label->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(8, 10, 0, 10)));
}

// ---- Shortcuts > Keybindings file (native/core/config/keybindings_page.h) ----

constexpr std::array<std::u16string_view, 2> kShortcutTabs = {u"Shortcuts", u"Keybindings file"};
constexpr int kKeysBoxHeight = 360;  // the most the text takes; it scrolls in its own box
constexpr int kKeysNumberWidth = 40;
constexpr int kKeysTextLeft = 60;  // the number, then the mark, then the text and under it the note
constexpr int kKeysTextRight = 14;

// One line of the file: its number, its mark, its text, and under it what it does. It is one item to a screen reader, and nothing in it takes the focus.
class KeybindingsLineView : public views::View {
  METADATA_HEADER(KeybindingsLineView, views::View)
 public:
  explicit KeybindingsLineView(const gfx::FontList& font) : font_(font) {
    text_ = AddChildView(std::make_unique<views::Label>());
    StyleLabel(text_, kText, 0);
    text_->SetFontList(font);
    // The file is read from the left whatever it holds.
    text_->SetDirectionalityMode(gfx::DirectionalityMode::DIRECTIONALITY_FORCE_LTR);
    note_ = AddChildView(std::make_unique<views::Label>());
    StyleLabel(note_, kMuted, -1);
    note_->SetDirectionalityMode(gfx::DirectionalityMode::DIRECTIONALITY_FORCE_LTR);
    GetViewAccessibility().SetRole(ax::mojom::Role::kListItem);
    GetViewAccessibility().SetIsLeaf(true);
  }
  void Show(const config::KeybindingsPageRow& row) {
    if (row == row_) return;
    row_ = row;
    text_->SetText(base::UTF8ToUTF16(row.text));
    note_->SetText(base::UTF8ToUTF16(row.note));
    note_->SetVisible(!row.note.empty());
    GetViewAccessibility().SetName(base::UTF8ToUTF16(row.spoken));
    measured_width_ = -1;
    InvalidateLayout();
    SchedulePaint();
  }
  size_t number() const { return row_.number; }
  // Measured once for each width: a long file is laid out more than once for one change.
  int HeightAt(int width) const {
    if (width != measured_width_) {
      const int room = TextRoom(width);
      measured_width_ = width;
      text_height_ = std::max(font_.GetHeight(), text_->GetHeightForWidth(room));
      note_height_ = note_->GetVisible() ? note_->GetHeightForWidth(room) : 0;
    }
    return text_height_ + note_height_ + 4;
  }
  void Layout(PassKey) override {
    HeightAt(width());
    text_->SetBoundsRect(gfx::Rect(kKeysTextLeft, 2, TextRoom(width()), text_height_));
    note_->SetBoundsRect(gfx::Rect(kKeysTextLeft, 2 + text_height_, TextRoom(width()), note_height_));
  }
  void OnPaint(gfx::Canvas* canvas) override {
    views::View::OnPaint(canvas);
    canvas->DrawStringRectWithFlags(base::NumberToString16(row_.number), font_, kMuted, gfx::Rect(0, 2, kKeysNumberWidth, font_.GetHeight()),
                                    gfx::Canvas::TEXT_ALIGN_RIGHT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    // A bar for a change of a default, a sign for a warning: told apart by their shape.
    if (row_.mark == config::KeyLineMark::kChanges) {
      canvas->FillRect(gfx::Rect(kKeysNumberWidth + 9, 2, 3, height() - 4), kAccent);
    } else if (row_.mark == config::KeyLineMark::kWarning) {
      gfx::ScopedCanvas scoped(canvas);
      canvas->Translate(gfx::Vector2d(kKeysNumberWidth + 4, 2 + (font_.GetHeight() - 12) / 2));
      gfx::PaintVectorIcon(canvas, vector_icons::kWarningIcon, 12, kText);
    }
  }
 private:
  static int TextRoom(int width) { return std::max(1, width - kKeysTextLeft - kKeysTextRight); }
  const gfx::FontList font_;
  config::KeybindingsPageRow row_;
  raw_ptr<views::Label> text_ = nullptr;
  raw_ptr<views::Label> note_ = nullptr;
  mutable int measured_width_ = -1;
  mutable int text_height_ = 0;
  mutable int note_height_ = 0;
};
BEGIN_METADATA(KeybindingsLineView)
END_METADATA

// The lines, one under the other. Its rows are changed where they are when the file changes, so a screen reader stays on the line it was on.
class KeybindingsLinesView : public views::View {
  METADATA_HEADER(KeybindingsLinesView, views::View)
 public:
  KeybindingsLinesView()
      : font_(std::vector<std::string>(std::begin(kDiffFontFamilies), std::end(kDiffFontFamilies)), gfx::Font::NORMAL, 12, gfx::Font::Weight::NORMAL) {
    GetViewAccessibility().SetRole(ax::mojom::Role::kList);
    GetViewAccessibility().SetName(u"Lines of keybindings.toml");
  }
  // A line's row stays its row while the filter hides others: both lists are in the order of the lines' numbers.
  void Show(const std::vector<config::KeybindingsPageRow>& rows) {
    std::vector<raw_ptr<KeybindingsLineView>> now;
    now.reserve(rows.size());
    size_t old = 0;
    auto drop = [this, &old] {
      KeybindingsLineView* const gone = rows_[old];
      rows_[old] = nullptr;
      ++old;
      RemoveChildViewT(gone);
    };
    for (const config::KeybindingsPageRow& row : rows) {
      while (old < rows_.size() && rows_[old]->number() < row.number) drop();
      if (old < rows_.size() && rows_[old]->number() == row.number) {
        now.push_back(rows_[old++]);
      } else {
        now.push_back(AddChildViewAt(std::make_unique<KeybindingsLineView>(font_), now.size()));
      }
      now.back()->Show(row);
    }
    while (old < rows_.size()) drop();
    rows_ = std::move(now);
    InvalidateLayout();
  }
  // The row at `y`, and how far below its top that is.
  std::pair<size_t, int> RowAt(int y) const {
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (rows_[i]->bounds().bottom() > y) return {i, y - rows_[i]->y()};
    }
    return {0, 0};
  }
  // The place `below` the top of a row, or its last pixel when the row is no longer that high.
  int PlaceIn(size_t row, int below) const {
    return row < rows_.size() ? rows_[row]->y() + std::clamp(below, 0, std::max(0, rows_[row]->height() - 1)) : 0;
  }
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available_size) const override {
    const int width = available_size.width().is_bounded() ? available_size.width().value() : kDiffWidth;
    int height = 2 * kPadding;
    for (const KeybindingsLineView* row : rows_) height += row->HeightAt(width);
    return gfx::Size(width, height);
  }
  void Layout(PassKey) override {
    int y = kPadding;
    for (KeybindingsLineView* row : rows_) {
      row->SetBoundsRect(gfx::Rect(0, y, width(), row->HeightAt(width())));
      y = row->bounds().bottom();
    }
  }
 private:
  static constexpr int kPadding = 6;
  const gfx::FontList font_;
  std::vector<raw_ptr<KeybindingsLineView>> rows_;
};
BEGIN_METADATA(KeybindingsLinesView)
END_METADATA

// The page under the tabs: what BuildKeybindingsPage says, and nothing decided here. Built once for each visit and then changed where it is, so that the focus and the place
// in the text stay while the file changes under it.
class KeybindingsFilePane : public views::View {
  METADATA_HEADER(KeybindingsFilePane, views::View)
 public:
  struct Actions {
    base::RepeatingCallback<void(bool)> only_changes;
    base::RepeatingClosure open_file, show_file, open_folder;
  };
  KeybindingsFilePane(const Actions& actions, bool only_changes) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
    auto* card = AddChildView(std::make_unique<SettingsGroup>());
    head_ = card->AddChildView(std::make_unique<SettingsRow>(true, std::u16string()));
    message_ = head_->AddSubtitle(std::u16string());
    filter_row_ = card->AddChildView(std::make_unique<SettingsRow>(true, u"Only changes"));
    auto* toggle = filter_row_->AddChildView(std::make_unique<SettingsSwitch>());
    StyleToggle(toggle);
    toggle->GetViewAccessibility().SetName(u"Only changes");
    toggle->SetIsOn(only_changes);
    toggle->SetCallback(base::BindRepeating([](const base::RepeatingCallback<void(bool)>& changed, views::ToggleButton* button) { changed.Run(button->GetIsOn()); },
                                            actions.only_changes, base::Unretained(toggle)));
    auto box = std::make_unique<views::ScrollView>();
    crescent::UseSubtleScrollBars(box.get(), kText);
    box->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
    box->SetBackgroundColor(kCard);
    box->ClipHeightTo(0, kKeysBoxHeight);
    lines_ = box->SetContents(std::make_unique<KeybindingsLinesView>());
    // One stop of the Tab key; the arrow and page keys scroll it.
    box->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
    views::FocusRing::Install(box.get());
    box->GetViewAccessibility().SetName(u"keybindings.toml");
    // Clear of the card's round corners.
    box_room_ = card->AddChildView(std::make_unique<views::View>());
    box_room_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(3, 3, 10, 3)));
    box_ = box_room_->AddChildView(std::move(box));
    more_ = AddChildView(std::make_unique<views::Label>());
    StylePageFootnote(more_);
    auto* buttons = AddChildView(std::make_unique<views::View>());
    auto* layout = buttons->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, 0, 0, 0), 8));
    layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
    open_file_ = AddButton(buttons, u"Open in Editor", actions.open_file);
    show_file_ = AddButton(buttons, u"Show in Folder", actions.show_file);
    open_folder_ = AddButton(buttons, u"Open Config Folder", actions.open_folder);
    status_ = AddChildView(std::make_unique<views::Label>());
    StylePageFootnote(status_);
    status_->SetVisible(false);
  }
  // Shows `page` in place of what is shown. The line at the top of the box stays there; when it has gone, the one that took its place does.
  void Show(const config::KeybindingsPage& page) {
    if (shown_ && page == page_) return;
    // While all of them fit there is no place to read off: the one before is kept, for when the filter is turned off.
    if (!page_.rows.empty() && lines_->height() > box_->GetVisibleRect().height()) {
      const int y = box_->GetVisibleRect().y();
      const auto [row, below] = lines_->RowAt(y);
      place_line_ = y <= 0 ? 0 : page_.rows[std::min(row, page_.rows.size() - 1)].number;
      place_below_ = below;
    }
    page_ = page;
    shown_ = true;
    // With no file to name, the message is the title.
    head_->title()->SetText(base::UTF8ToUTF16(page.heading.empty() ? page.message : page.heading));
    message_->SetText(base::UTF8ToUTF16(page.message));
    message_->SetVisible(!page.heading.empty() && !page.message.empty());
    filter_row_->SetVisible(page.filter);
    lines_->Show(page.rows);
    box_room_->SetVisible(!page.rows.empty());
    more_->SetText(base::UTF8ToUTF16(page.more));
    more_->SetVisible(!page.more.empty());
    open_file_->SetVisible(page.open_file);
    show_file_->SetVisible(page.show_file);
    open_folder_->SetVisible(page.open_folder);
    InvalidateLayout();
    if (!GetWidget() || page.rows.empty()) return;
    GetWidget()->LayoutRootViewIfNecessary();
    const size_t row = config::RowForLine(page.rows, place_line_);
    const int top = place_line_ == 0 ? 0 : lines_->PlaceIn(row, page.rows[row].number == place_line_ ? place_below_ : 0);
    box_->ScrollToOffset(gfx::PointF(0, std::clamp(top, 0, std::max(0, lines_->height() - box_->GetVisibleRect().height()))));
  }
  // How opening the file went, under the buttons; empty when there is nothing to say.
  void Say(const std::u16string& text) {
    status_->SetText(text);
    status_->SetVisible(!text.empty());
    InvalidateLayout();
    if (!text.empty()) GetViewAccessibility().AnnouncePolitely(text);
  }
 private:
  static views::LabelButton* AddButton(views::View* row, const std::u16string& text, const base::RepeatingClosure& action) {
    auto* button = row->AddChildView(std::make_unique<views::LabelButton>(action, text));
    StyleButton(button);
    button->GetViewAccessibility().SetName(text);
    return button;
  }
  config::KeybindingsPage page_;
  bool shown_ = false;
  // The line at the top of the box when there last were more lines than fit (0: the box was at its top), and how much of it is above the box.
  size_t place_line_ = 0;
  int place_below_ = 0;
  raw_ptr<SettingsRow> head_ = nullptr;
  raw_ptr<views::Label> message_ = nullptr;
  raw_ptr<SettingsRow> filter_row_ = nullptr;
  raw_ptr<views::View> box_room_ = nullptr;
  raw_ptr<views::ScrollView> box_ = nullptr;
  raw_ptr<KeybindingsLinesView> lines_ = nullptr;
  raw_ptr<views::Label> more_ = nullptr;
  raw_ptr<views::LabelButton> open_file_ = nullptr;
  raw_ptr<views::LabelButton> show_file_ = nullptr;
  raw_ptr<views::LabelButton> open_folder_ = nullptr;
  raw_ptr<views::Label> status_ = nullptr;
};
BEGIN_METADATA(KeybindingsFilePane)
END_METADATA

// ---- The Theme section of a Profile's page (crescent/theme_choices.h) ----

constexpr SkColor kThemeCard = SkColorSetRGB(49, 48, 48);
constexpr SkColor kThemeCardHover = SkColorSetRGB(58, 57, 57);
constexpr int kThemeCardsPerLine = 4;
constexpr int kShadeDotsPerLine = 9;
// The two radio groups' numbers (views::View::SetGroup), apart from the page's other radio buttons.
constexpr int kThemeCardGroup = 41;
constexpr int kShadeDotGroup = 42;

cc::PaintFlags DashedStroke(SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.5f);
  flags.setColor(color);
  constexpr float kDashes[] = {3.5f, 3.f};
  flags.setPathEffect(cc::PathEffect::MakeDash(kDashes, 2, 0));
  return flags;
}

// A card or dot of the section. The cards, and the dots, are one Tab stop each (the chosen one, else the first); the arrow keys move among those of `group`,
// `per_line` to a line (GridStep), and Space or Return chooses.
class ThemeChoiceButton : public views::Button {
  METADATA_HEADER(ThemeChoiceButton, views::Button)
 public:
  ThemeChoiceButton(PressedCallback callback, views::View* group, int number, int per_line, bool end_aligned)
      : views::Button(std::move(callback)), group_(group), per_line_(per_line), end_aligned_(end_aligned) {
    SetFocusBehavior(FocusBehavior::ALWAYS);
    SetGroup(number);
  }
  virtual bool chosen() const = 0;

  bool IsGroupFocusTraversable() const override { return false; }
  views::View* GetSelectedViewForGroup(int) override {
    const std::vector<ThemeChoiceButton*> all = All();
    const auto at = std::ranges::find_if(all, [](const ThemeChoiceButton* choice) { return choice->chosen(); });
    return at != all.end() ? *at : all.empty() ? nullptr : all.front();
  }
  // The arrow keys come here, not to the focus manager's own walk of a group, which knows one line only.
  bool SkipDefaultKeyEventProcessing(const ui::KeyEvent& event) override {
    const ui::KeyboardCode key = event.key_code();
    if (key == ui::VKEY_LEFT || key == ui::VKEY_RIGHT || key == ui::VKEY_UP || key == ui::VKEY_DOWN) return true;
    return views::Button::SkipDefaultKeyEventProcessing(event);
  }
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    // On a Mac a button takes Space only.
    if (event.key_code() == ui::VKEY_RETURN) {
      NotifyClick(event);
      return true;
    }
    const int forward = base::i18n::IsRTL() ? -1 : 1;
    int across = 0, down = 0;
    switch (event.key_code()) {
      case ui::VKEY_LEFT: across = -forward; break;
      case ui::VKEY_RIGHT: across = forward; break;
      case ui::VKEY_UP: down = -1; break;
      case ui::VKEY_DOWN: down = 1; break;
      default: return views::Button::OnKeyPressed(event);
    }
    const std::vector<ThemeChoiceButton*> all = All();
    const auto at = std::ranges::find(all, this);
    if (at != all.end()) {
      all[GridStep(static_cast<int>(at - all.begin()), static_cast<int>(all.size()), per_line_, across, down, end_aligned_)]
          ->RequestFocus();
    }
    return true;
  }
 private:
  std::vector<ThemeChoiceButton*> All() const {
    std::vector<ThemeChoiceButton*> all;
    Collect(group_, &all);
    return all;
  }
  static void Collect(views::View* parent, std::vector<ThemeChoiceButton*>* all) {
    for (views::View* child : parent->children()) {
      if (auto* choice = views::AsViewClass<ThemeChoiceButton>(child)) all->push_back(choice);
      else Collect(child, all);
    }
  }
  const raw_ptr<views::View> group_;
  const int per_line_;
  const bool end_aligned_;
};
BEGIN_METADATA(ThemeChoiceButton)
END_METADATA

// One card: a picture of the theme with its name under it, a tag for a theme of one's own and an accent ring when it is the Profile's. A radio button to the
// keyboard and to screen readers. The last card, "Custom…", is a button with a dashed outline and a "+".
class ThemeCardButton : public ThemeChoiceButton {
  METADATA_HEADER(ThemeCardButton, ThemeChoiceButton)
 public:
  static constexpr int kPictureWidth = 92;
  static constexpr int kPictureHeight = 48;
  ThemeCardButton(PressedCallback callback, views::View* group, const ThemeCardChoice& card, const gfx::ImageSkia& picture,
                  const std::u16string& summary)
      : ThemeChoiceButton(std::move(callback), group, kThemeCardGroup, kThemeCardsPerLine, /*end_aligned=*/false),
        name_(card.name), tag_(card.tag), picture_(picture), selected_(card.selected), custom_(card.custom) {
    SetPreferredSize(gfx::Size(kPictureWidth + 12, kPictureHeight + 32));
    views::InstallRoundRectHighlightPathGenerator(this, gfx::Insets(), 9);
    views::FocusRing::Install(this);
    auto& accessibility = GetViewAccessibility();
    accessibility.SetName(card.accessible_name);
    if (custom_) {
      accessibility.SetRole(ax::mojom::Role::kButton);
      SetTooltipText(u"Pick colours of your own");
    } else {
      accessibility.SetRole(ax::mojom::Role::kRadioButton);
      accessibility.SetCheckedState(selected_ ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
      std::u16string detail = tag_;
      if (!summary.empty()) detail += (detail.empty() ? u"" : u". ") + summary;
      if (!detail.empty()) accessibility.SetDescription(detail);
      SetTooltipText(summary.empty() ? name_ : name_ + u" — " + summary);
    }
  }
  bool chosen() const override { return selected_; }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    const gfx::RectF all(GetLocalBounds());
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(GetState() == STATE_HOVERED || GetState() == STATE_PRESSED ? kThemeCardHover : kThemeCard);
    canvas->DrawRoundRect(all, 9, fill);
    const gfx::Rect picture((width() - kPictureWidth) / 2, 7, kPictureWidth, kPictureHeight);
    if (custom_) {
      canvas->DrawRoundRect(gfx::RectF(picture), 6, DashedStroke(kMuted));
      cc::PaintFlags plus;
      plus.setAntiAlias(true);
      plus.setStrokeWidth(1.5f);
      plus.setStyle(cc::PaintFlags::kStroke_Style);
      plus.setColor(kMuted);
      const gfx::PointF center = gfx::RectF(picture).CenterPoint();
      canvas->DrawLine(center + gfx::Vector2dF(-7, 0), center + gfx::Vector2dF(7, 0), plus);
      canvas->DrawLine(center + gfx::Vector2dF(0, -7), center + gfx::Vector2dF(0, 7), plus);
    } else {
      canvas->DrawImageInt(picture_, picture.x(), picture.y());
    }
    const gfx::FontList small = gfx::FontList().DeriveWithSizeDelta(-1);
    canvas->DrawStringRectWithFlags(name_, small, GetEnabled() ? kText : kMuted,
                                    gfx::Rect(4, picture.bottom() + 5, width() - 8, 18), gfx::Canvas::TEXT_ALIGN_CENTER);
    PaintTag(canvas);
    if (selected_) {
      cc::PaintFlags ring;
      ring.setAntiAlias(true);
      ring.setStyle(cc::PaintFlags::kStroke_Style);
      ring.setStrokeWidth(2);
      ring.setColor(kAccent);
      gfx::RectF edge = all;
      edge.Inset(1);
      canvas->DrawRoundRect(edge, 8, ring);
    }
  }
 private:
  // The tag's place and look (its words are crescent::ThemeCardTag's).
  void PaintTag(gfx::Canvas* canvas) {
    if (tag_.empty()) return;
    const gfx::FontList font = gfx::FontList().DeriveWithSizeDelta(-3);
    const int wide = gfx::GetStringWidth(tag_, font) + 8;
    const gfx::Rect pill(width() - wide - 4, 3, wide, 13);
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(SkColorSetRGB(74, 73, 76));
    canvas->DrawRoundRect(gfx::RectF(pill), 4, fill);
    canvas->DrawStringRectWithFlags(tag_, font, kText, pill, gfx::Canvas::TEXT_ALIGN_CENTER);
  }
  const std::u16string name_;
  const std::u16string tag_;
  const gfx::ImageSkia picture_;
  const bool selected_;
  const bool custom_;
};
BEGIN_METADATA(ThemeCardButton)
END_METADATA

// One round dot of the shades row: a shade, the picked colours or "+". The selected one has a ring, shows a pencil under the pointer, and edits its colours when
// pressed again; its menu has the same as "Edit colours…", for the keyboard and screen readers.
class ShadeDotButton : public ThemeChoiceButton, public views::ContextMenuController, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(ShadeDotButton, ThemeChoiceButton)
 public:
  ShadeDotButton(PressedCallback callback, views::View* group, const ShadeDot& dot, base::RepeatingCallback<void(views::View*)> edit)
      : ThemeChoiceButton(std::move(callback), group, kShadeDotGroup, kShadeDotsPerLine, /*end_aligned=*/true),
        dot_(dot), edit_(std::move(edit)), menu_(this) {
    SetPreferredSize(gfx::Size(28, 28));
    views::InstallCircleHighlightPathGenerator(this);
    views::FocusRing::Install(this);
    auto& accessibility = GetViewAccessibility();
    accessibility.SetName(dot_.accessible_name);
    if (dot_.kind == ShadeDotKind::kAdd) {
      accessibility.SetRole(ax::mojom::Role::kButton);
    } else {
      accessibility.SetRole(ax::mojom::Role::kRadioButton);
      accessibility.SetCheckedState(dot_.selected ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
    }
    SetTooltipText(dot_.name);
    if (dot_.selected) {
      accessibility.SetDescription(kEditColoursAction);
      SetTooltipText(dot_.name + u" — " + kEditColoursAction);
      menu_.AddItem(1, kEditColoursAction);
      set_context_menu_controller(this);
    }
  }
  ~ShadeDotButton() override { set_context_menu_controller(nullptr); }

  bool chosen() const override { return dot_.selected; }
  // The same dot in other colours (a colour is being picked).
  void SetColours(const std::vector<PrismColor>& colours) {
    if (dot_.colours == colours) return;
    dot_.colours = colours;
    SchedulePaint();
  }

  void ExecuteCommand(int, int) override { edit_.Run(this); }
  void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point, ui::mojom::MenuSourceType source) override {
    if (!GetWidget() || !GetEnabled()) return;
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::CONTEXT_MENU);
    runner_->RunMenuAt(GetWidget(), nullptr, gfx::Rect(point, gfx::Size()), views::MenuAnchorPosition::kTopLeft, source);
  }

  void PaintButtonContents(gfx::Canvas* canvas) override {
    const gfx::PointF center(width() / 2.0f, height() / 2.0f);
    constexpr float kRadius = 10;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    if (dot_.kind == ShadeDotKind::kAdd) {
      canvas->DrawCircle(center, kRadius - 0.75f, DashedStroke(kMuted));
      flags.setStyle(cc::PaintFlags::kStroke_Style);
      flags.setStrokeWidth(1.5f);
      flags.setColor(kMuted);
      canvas->DrawLine(center + gfx::Vector2dF(-4, 0), center + gfx::Vector2dF(4, 0), flags);
      canvas->DrawLine(center + gfx::Vector2dF(0, -4), center + gfx::Vector2dF(0, 4), flags);
      return;
    }
    if (dot_.colours.size() > 1) {
      // Two or three colours, corner to corner.
      const SkPoint points[2] = {SkPoint::Make(center.x() - kRadius * 0.7f, center.y() - kRadius * 0.7f),
                                 SkPoint::Make(center.x() + kRadius * 0.7f, center.y() + kRadius * 0.7f)};
      std::array<SkColor4f, 3> colours;
      std::array<SkScalar, 3> stops;
      const size_t count = std::min<size_t>(dot_.colours.size(), 3);
      for (size_t i = 0; i < count; ++i) {
        colours[i] = SkColor4f::FromColor(SkColor(dot_.colours[i]));
        stops[i] = static_cast<SkScalar>(i) / (count - 1);
      }
      flags.setShader(cc::PaintShader::MakeLinearGradient(points, colours.data(), stops.data(), static_cast<int>(count),
                                                          SkTileMode::kClamp));
    } else if (!dot_.colours.empty()) {
      flags.setColor(SkColor(dot_.colours.front()));
    }
    canvas->DrawCircle(center, kRadius, flags);
    cc::PaintFlags edge;
    edge.setAntiAlias(true);
    edge.setStyle(cc::PaintFlags::kStroke_Style);
    edge.setStrokeWidth(1);
    edge.setColor(SkColorSetA(SK_ColorWHITE, 0x40));  // a black shade still reads on the card
    canvas->DrawCircle(center, kRadius - 0.5f, edge);
    if (!dot_.selected) return;
    edge.setStrokeWidth(2);
    edge.setColor(kAccent);
    canvas->DrawCircle(center, kRadius + 3, edge);
    if (GetState() == STATE_HOVERED || GetState() == STATE_PRESSED) {
      cc::PaintFlags shade;
      shade.setAntiAlias(true);
      shade.setColor(SkColorSetA(SK_ColorBLACK, 0x90));
      canvas->DrawCircle(center, kRadius, shade);
      gfx::ScopedCanvas scoped(canvas);
      canvas->Translate(gfx::Vector2d((width() - 12) / 2, (height() - 12) / 2));
      gfx::PaintVectorIcon(canvas, vector_icons::kEditIcon, 12, SK_ColorWHITE);
    }
  }
 private:
  ShadeDot dot_;
  const base::RepeatingCallback<void(views::View*)> edit_;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
};
BEGIN_METADATA(ShadeDotButton)
END_METADATA

// The section: the theme cards, then the chosen theme's shades, mode, texture, grain and glow. It follows the Profile's theme and the person's themes: built
// again only where what it is made of changes (ThemeSectionShape), keeping keyboard focus on the control that had it, and else repainted. Not while a dial is
// being dragged.
class ProfileThemeSection : public views::View {
  METADATA_HEADER(ProfileThemeSection, views::View)
 public:
  struct Actions {
    // Prism's Spectrum or Mono, and the line under it when settings.toml sets it.
    base::RepeatingCallback<void(AppearanceMode)> choose_mode;
    base::RepeatingCallback<void(views::View*)> add_mode_note;
    base::RepeatingClosure resized;  // the page's height may have changed
    // The colour bubble (ShowProfileColourPopover), with the control that opened it. The window hears of these: the page may be drawn again meanwhile.
    base::RepeatingCallback<void(ThemeFocusTarget, bool)> colours_closed;
    base::RepeatingClosure theme_saved;
    base::RepeatingCallback<void(ThemeFocusTarget)> save_dialog_closed;
  };
  ProfileThemeSection(base::WeakPtr<BrowserWindowInterface> browser, PickedColourMemory* picked, Actions actions)
      : browser_(std::move(browser)), picked_(picked), actions_(std::move(actions)) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
    if (browser_) Build(Current());
    // A theme's file can break, or be fixed, without the list of themes changing: the line under the grid follows (the section is built again only then).
    if (auto* service = ConfigService::Get()) config_files_ = service->Subscribe(base::BindRepeating(&ProfileThemeSection::QueueRebuild, base::Unretained(this)));
    // The cards say which themes are synced.
    theme_sync_ = SubscribeThemeSync(base::BindRepeating(&ProfileThemeSection::QueueRebuild, base::Unretained(this)));
  }
  ~ProfileThemeSection() override {
    weak_.InvalidateWeakPtrs();
    dots_.clear();
    RemoveAllChildViews();
  }
  void QueueRebuild() {
    rebuild_wanted_ = true;
    if (rebuild_posted_ || dragging_) return;
    rebuild_posted_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&ProfileThemeSection::Rebuild, weak_.GetWeakPtr()));
  }
  // The person's themes were read again: the pictures of those that changed are drawn anew.
  void ThemesChanged() {
    pictures_.Drop(ChangedUserThemes());
    built_.reset();
    QueueRebuild();
  }
  // Puts keyboard focus on the first of `targets` there is. `unless_elsewhere`: not where focus has gone to something outside the section.
  void FocusOn(const std::vector<ThemeFocusTarget>& targets, bool unless_elsewhere) {
    auto* focus = GetFocusManager();
    if (!focus || (unless_elsewhere && focus->GetFocusedView() && !Contains(focus->GetFocusedView()))) return;
    for (const ThemeFocusTarget target : targets) {
      views::View* view = Tracked(target).view();
      if (view && view->GetViewAccessibility().IsAccessibilityFocusable()) {
        view->RequestFocus();
        return;
      }
    }
  }

 private:
  views::ViewTracker& Tracked(ThemeFocusTarget target) {
    switch (target) {
      case ThemeFocusTarget::kSelectedDot: return selected_dot_;
      case ThemeFocusTarget::kPlusDot: return plus_dot_;
      case ThemeFocusTarget::kCustomCard: return custom_card_;
      case ThemeFocusTarget::kSelectedCard: break;
    }
    return selected_card_;
  }
  // The Profile's theme now, its picked colours taken note of.
  ThemeSettings Current() {
    const ThemeSettings current = ReadThemeSettings(browser_->GetProfile()->GetPrefs());
    picked_->Note(current);
    return current;
  }
  ThemeSectionShape Shape(const ThemeSettings& current) const {
    ThemeSectionShape shape = ShapeOfThemeSection(current, ThemePrefsWritable(Prefs()), CurrentThemeTokens(browser_->GetProfile()).dark,
                                                  picked_->Find(current.theme.id).has_value());
    if (auto* service = ConfigService::Get()) shape.problem = base::UTF8ToUTF16(config::KeptThemeLine(service->themes(), current.theme.id));
    shape.synced = SyncedThemeIds();
    return shape;
  }
  void Rebuild() {
    rebuild_posted_ = false;
    if (dragging_ || !rebuild_wanted_ || !browser_) return;
    rebuild_wanted_ = false;
    const ThemeSettings current = Current();
    if (built_ && *built_ == Shape(current)) {
      Repaint(current);
      return;
    }
    std::u16string focused;
    auto* focus = GetFocusManager();
    if (focus && focus->GetFocusedView() && Contains(focus->GetFocusedView()))
      focused = focus->GetFocusedView()->GetViewAccessibility().GetCachedName();
    dots_.clear();
    RemoveAllChildViews();
    Build(current);
    if (!focused.empty()) {
      if (views::View* again = Named(this, focused)) again->RequestFocus();
    }
    PreferredSizeChanged();
    if (actions_.resized) actions_.resized.Run();
  }
  // What a change may alter without altering the shape: the picked colours' dot. The dials follow the Profile themselves.
  void Repaint(const ThemeSettings& current) {
    const std::vector<ShadeDot> shades = ProfileShadeDots(current, picked_->Find(current.theme.id));
    for (size_t i = 0; i < dots_.size() && i < shades.size(); ++i) dots_[i]->SetColours(shades[i].colours);
  }
  static views::View* Named(views::View* parent, const std::u16string& name) {
    for (views::View* child : parent->children()) {
      if (child->GetViewAccessibility().IsAccessibilityFocusable() && child->GetViewAccessibility().GetCachedName() == name) return child;
      if (views::View* found = Named(child, name)) return found;
    }
    return nullptr;
  }
  void Dragging(bool dragging) {
    dragging_ = dragging;
    if (!dragging_ && rebuild_wanted_) QueueRebuild();
  }

  void Header(const std::u16string& text) {
    StylePageHeader(AddChildView(std::make_unique<views::Label>(text)), children().empty());
  }
  void Footnote(const std::u16string& text) {
    auto* label = AddChildView(std::make_unique<views::Label>(text));
    StylePageFootnote(label);
    label->SetMultiLine(true);
  }

  void Build(const ThemeSettings& current) {
    const bool writable = ThemePrefsWritable(Prefs());
    built_ = Shape(current);
    Cards(current, writable);
    Options(current, writable);
  }

  void Cards(const ThemeSettings& current, bool writable) {
    Header(u"Theme");
    auto* group = AddChildView(std::make_unique<SettingsGroup>());
    auto* grid = group->AddChildView(std::make_unique<views::View>());
    grid->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(10), 10));
    grid->GetViewAccessibility().SetRole(ax::mojom::Role::kRadioGroup);
    grid->GetViewAccessibility().SetName(u"Themes");
    const bool dark_now = CurrentThemeTokens(browser_->GetProfile()).dark;
    const std::vector<ThemeCardChoice> cards = ProfileThemeCards(current, built_->synced);
    const int themes = static_cast<int>(std::ranges::count_if(cards, [](const ThemeCardChoice& card) { return !card.custom; }));
    views::View* line = nullptr;
    views::BoxLayout* line_layout = nullptr;
    for (size_t i = 0; i < cards.size(); ++i) {
      if (i % kThemeCardsPerLine == 0) {
        line = grid->AddChildView(std::make_unique<views::View>());
        line_layout = line->SetLayoutManager(
            std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 10));
      }
      const ThemeCardChoice& card = cards[i];
      auto pressed = card.custom ? base::BindRepeating(&ProfileThemeSection::ChooseCustom, weak_.GetWeakPtr())
                                 : base::BindRepeating(&ProfileThemeSection::ChooseTheme, weak_.GetWeakPtr(), card.theme);
      auto* button = line->AddChildView(std::make_unique<ThemeCardButton>(
          std::move(pressed), grid, card, card.custom ? gfx::ImageSkia() : Picture(card.theme, current.prism_mode, dark_now),
          card.custom ? std::u16string() : ThemeSummary(card.theme)));
      if (card.custom) {
        custom_card_.SetView(button);
      } else {
        // "n of m" to a screen reader: the themes, not Custom….
        button->GetViewAccessibility().SetPosInSet(static_cast<int>(i) + 1);
        button->GetViewAccessibility().SetSetSize(themes);
        if (card.selected) selected_card_.SetView(button);
      }
      button->SetEnabled(writable);
      line_layout->SetFlexForView(button, 1);
    }
    // The last line's cards are as wide as the others'.
    for (size_t i = cards.size(); i % kThemeCardsPerLine; ++i) {
      auto* gap = line->AddChildView(std::make_unique<views::View>());
      gap->SetPreferredSize(gfx::Size(ThemeCardButton::kPictureWidth + 12, 1));
      line_layout->SetFlexForView(gap, 1);
    }
    if (!built_->problem.empty()) Footnote(built_->problem);
    if (ThemeMissing(current.theme)) Footnote(ThemeName(current.theme) + u" isn't on this computer");
    Footnote(u"Each Profile keeps its own theme. The whole window follows it: sidebar, page bars, command bar, toasts and the Start Page.");
    Footnote(phone_sync::kPhoneSyncAvailable ? u"Your own themes come from the config folder's themes folder. Settings > Account can keep them the same on your computers."
                                             : u"Your own themes come from the config folder's themes folder.");
  }

  const gfx::ImageSkia& Picture(const ThemeRef& theme, AppearanceMode mode, bool dark) {
    return pictures_.Get(theme, mode, dark, [&] {
      return BuildThemePreview(ThemeCardLook(theme, mode), dark, ThemeCardButton::kPictureWidth, ThemeCardButton::kPictureHeight, 2.f);
    });
  }

  void Options(const ThemeSettings& current, bool writable) {
    Header(ThemeName(current.theme));
    auto* group = AddChildView(std::make_unique<SettingsGroup>());
    if (current.theme.rules == Theme::kPrism) {
      ModeRows(group);
    } else {
      Shades(group, current, writable);
    }
    auto popup = [&](const std::u16string& name, std::vector<std::u16string> items, size_t selected,
                     base::RepeatingCallback<void(size_t)> chosen) {
      auto* row = group->AddChildView(std::make_unique<SettingsRow>(true, name));
      row->AddChildView(std::make_unique<PopupValue>(name, std::move(items), std::optional<size_t>(selected), std::move(chosen)))
          ->SetEnabledLook(writable);
    };
    if (ThemeHasScheme(current.theme.rules)) {
      // A palette is written in one mode, which stands where "Match system" does for the others.
      popup(u"Appearance", {current.theme.rules == Theme::kPalette ? u"Theme's own" : u"Match system", u"Light", u"Dark"},
            current.scheme() == ThemeScheme::kLight ? 1 : current.scheme() == ThemeScheme::kDark ? 2 : 0,
            base::BindRepeating(&ProfileThemeSection::ChooseScheme, weak_.GetWeakPtr()));
    }
    popup(u"Texture", ProfileTextureNames(current), TextureChoiceIndex(current),
          base::BindRepeating(&ProfileThemeSection::ChooseTexture, weak_.GetWeakPtr()));
    if (RulesUseGrainAndGlow(current.theme.rules)) {
      for (const bool grain : {true, false}) {
        auto* row = group->AddChildView(std::make_unique<SettingsRow>(true, grain ? u"Grain" : u"Glow"));
        row->AddChildView(CreateProfileThemeLevel(browser_->GetProfile(), grain, kText, kCard, kAccent,
                                                  base::BindRepeating(&ProfileThemeSection::Dragging, weak_.GetWeakPtr())))
            ->SetEnabled(writable);
      }
    }
  }

  void ModeRows(SettingsGroup* group) {
    PrefService* prefs = browser_->GetProfile()->GetPrefs();
    const AppearanceMode mode = ReadAppearanceMode(prefs);
    const auto* mode_pref = prefs->FindPreference(kAppearanceModePref);
    const FileSettings::RowState mode_file = FileSettings::Get().Row(kAppearanceModePref, prefs);
    const bool mode_writable = mode_file.file_controlled ? mode_file.writable : (mode_pref && mode_pref->IsUserModifiable());
    const std::array<std::pair<AppearanceMode, std::u16string_view>, 2> mode_rows = {{
        {AppearanceMode::kSpectrum, u"Spectrum — prismatic; each Space brings its own hues"},
        {AppearanceMode::kMono, u"Mono — graphite and titanium with an ice-blue glint, no hue"}}};
    for (const auto& [value, text] : mode_rows) {
      auto* row = group->AddChildView(std::make_unique<SettingsRow>(true, std::u16string(text)));
      auto* icon = row->AddChildView(std::make_unique<views::ImageView>());
      icon->SetImage(ui::ImageModel::FromImageSkia(gfx::ImageSkia::CreateFrom1xBitmap(
          BuildPrismMarkBitmap(value, 42, prism::kVoid1))));
      const std::u16string name = value == AppearanceMode::kMono ? u"Mono" : u"Spectrum";
      auto* radio = row->AddChildView(std::make_unique<views::RadioButton>(u"Use " + name + u" colour mode", 2));
      radio->SetChecked(value == mode);
      radio->SetEnabled(mode_writable);
      radio->SetCallback(base::BindRepeating(actions_.choose_mode, value));
    }
    actions_.add_mode_note.Run(group);
  }

  void Shades(SettingsGroup* group, const ThemeSettings& current, bool writable) {
    const std::u16string label = ThemePresetLabel(current.theme).empty() ? u"Colour" : ThemePresetLabel(current.theme);
    auto* row = group->AddChildView(std::make_unique<SettingsRow>(true, label));
    auto* dots = row->AddChildView(std::make_unique<views::View>());
    dots->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 4));
    dots->GetViewAccessibility().SetRole(ax::mojom::Role::kRadioGroup);
    dots->GetViewAccessibility().SetName(label);
    const std::vector<ShadeDot> shades = ProfileShadeDots(current, picked_->Find(current.theme.id));
    const int radios = static_cast<int>(std::ranges::count_if(shades, [](const ShadeDot& dot) { return dot.kind != ShadeDotKind::kAdd; }));
    views::View* line = nullptr;
    for (size_t i = 0; i < shades.size(); ++i) {
      if (i % kShadeDotsPerLine == 0) {
        line = dots->AddChildView(std::make_unique<views::View>());
        auto* layout = line->SetLayoutManager(
            std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
        layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
      }
      const ShadeDot& dot = shades[i];
      const ThemeFocusTarget opener = dot.kind == ShadeDotKind::kAdd ? ThemeFocusTarget::kPlusDot : ThemeFocusTarget::kSelectedDot;
      auto edit = base::BindRepeating(&ProfileThemeSection::EditColours, weak_.GetWeakPtr(), opener);
      auto* button = line->AddChildView(std::make_unique<ShadeDotButton>(views::Button::PressedCallback(), dots, dot, edit));
      // An editing press opens the colours at the dot itself.
      if (PressOf(dot) == ShadeDotPress::kEdit) {
        button->SetCallback(base::BindRepeating(edit, static_cast<views::View*>(button)));
      } else if (dot.kind == ShadeDotKind::kPicked) {
        button->SetCallback(base::BindRepeating(&ProfileThemeSection::ChoosePicked, weak_.GetWeakPtr()));
      } else {
        button->SetCallback(base::BindRepeating(&ProfileThemeSection::ChooseShade, weak_.GetWeakPtr(), dot.preset));
      }
      if (dot.kind == ShadeDotKind::kAdd) {
        plus_dot_.SetView(button);
      } else {
        button->GetViewAccessibility().SetPosInSet(static_cast<int>(i) + 1);
        button->GetViewAccessibility().SetSetSize(radios);
        if (dot.selected) selected_dot_.SetView(button);
      }
      button->SetEnabled(writable);
      dots_.push_back(button);
    }
  }

  PrefService* Prefs() const { return browser_ ? browser_->GetProfile()->GetPrefs() : nullptr; }
  // Changes of the Profile's theme; the section follows its prefs.
  void ChooseTheme(const ThemeRef& theme) {
    if (Prefs()) ChooseProfileTheme(Prefs(), theme);
  }
  void ChooseShade(const std::string& id) {
    if (Prefs()) ChooseProfileShade(Prefs(), id);
  }
  void ChoosePicked() {
    if (!Prefs()) return;
    if (const auto colours = picked_->Find(ReadTheme(Prefs()).id)) ChooseProfileColours(Prefs(), *colours);
  }
  void ChooseScheme(size_t index) {
    if (Prefs()) ChooseProfileScheme(Prefs(), index);
  }
  void ChooseTexture(size_t index) {
    if (!Prefs()) return;
    ChooseProfileTexture(Prefs(), index);
    // The theme's own texture picked by name stores nothing and is "Theme's own": the row is built again to say so, even where no pref changed.
    built_.reset();
    QueueRebuild();
  }
  void ChooseCustom() {
    if (custom_card_.view()) EditColours(ThemeFocusTarget::kCustomCard, custom_card_.view());
  }
  void EditColours(ThemeFocusTarget opener, views::View* anchor) {
    if (!browser_ || !anchor || !GetWidget()) return;
    ShowProfileColourPopover(browser_->GetProfile(), GetWidget(), anchor->GetBoundsInScreen(),
                             opener == ThemeFocusTarget::kCustomCard,
                             base::BindOnce(actions_.colours_closed, opener), actions_.theme_saved,
                             base::BindOnce(actions_.save_dialog_closed, opener));
  }

  const base::WeakPtr<BrowserWindowInterface> browser_;
  const raw_ptr<PickedColourMemory> picked_;
  const Actions actions_;
  ThemeCardPictures<gfx::ImageSkia> pictures_;
  std::optional<ThemeSectionShape> built_;
  std::vector<raw_ptr<ShadeDotButton>> dots_;
  views::ViewTracker selected_dot_, plus_dot_, custom_card_, selected_card_;
  bool dragging_ = false;
  bool rebuild_wanted_ = false;
  bool rebuild_posted_ = false;
  base::CallbackListSubscription theme_sync_;
  base::CallbackListSubscription config_files_;
  base::WeakPtrFactory<ProfileThemeSection> weak_{this};
};
BEGIN_METADATA(ProfileThemeSection)
END_METADATA

#if !BUILDFLAG(IS_WIN)
// Says once that the search engines of one open Profile changed. (The page's own observation is of the Profile of its window alone, and the notices do not say whose engines they are about.)
class SearchEnginesWatch : public TemplateURLServiceObserver {
 public:
  SearchEnginesWatch(TemplateURLService* engines, base::OnceClosure changed) : changed_(std::move(changed)) { observation_.Observe(engines); }
  SearchEnginesWatch(const SearchEnginesWatch&) = delete;
  SearchEnginesWatch& operator=(const SearchEnginesWatch&) = delete;
  ~SearchEnginesWatch() override = default;

  void OnTemplateURLServiceChanged() override {
    if (changed_) std::move(changed_).Run();
  }
  void OnTemplateURLServiceShuttingDown() override { observation_.Reset(); }

 private:
  base::OnceClosure changed_;
  base::ScopedObservation<TemplateURLService, TemplateURLServiceObserver> observation_{this};
};
#endif

class SettingsView : public views::View, public TemplateURLServiceObserver,
                     public ui::SelectFileDialog::Listener,
                     public ProfileManagerObserver, public ProfileObserver,
                     public ProfileAttributesStorageObserver,
                     public views::WidgetObserver {
  METADATA_HEADER(SettingsView, views::View)
 public:
  ~SettingsView() override {
    // The Theme section points at picked_colours_, which goes before the child views do.
    if (views::View* section = theme_section_.get()) {
      theme_section_ = nullptr;
      section->parent()->RemoveChildViewT(section);
    }
    if (folder_dialog_) folder_dialog_->ListenerDestroyed();
    // A sign-in this view started ends with it (Welcome does the same when its page goes). Its answer would reach a view that is going.
    if (!social_provider_.empty()) {
      weak_.InvalidateWeakPtrs();
      if (browser_) {
        if (auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile())) account->CancelSocialAuth();
      }
    }
  }
  SettingsView(BrowserWindowInterface* browser, views::DialogDelegate* dialog, size_t section = kPageGeneral, size_t sub = 0)
      : browser_(browser->GetWeakPtr()), dialog_(dialog) {
    SetPreferredSize(gfx::Size(780, 620));
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal));
    // The sidebar runs the full height of the window; on a Mac it is under the traffic lights.
    auto* sidebar = AddChildView(std::make_unique<views::View>());
    sidebar->SetBackground(views::CreateSolidBackground(kSidebar));
    sidebar->SetPreferredSize(gfx::Size(kPagesSidebarWidth, 0));
#if BUILDFLAG(IS_MAC)
    constexpr int kSidebarTop = 64;
#else
    constexpr int kSidebarTop = 16;
#endif
    sidebar->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(kSidebarTop, 10, 12, 10), 2));
    sidebar->GetViewAccessibility().SetRole(ax::mojom::Role::kNavigation);
    sidebar->GetViewAccessibility().SetName(u"Settings pages");
    for (size_t i = 0; i < kSections.size(); ++i) {
      auto* button = sidebar->AddChildView(std::make_unique<SettingsTabButton>(
          base::BindRepeating(&SettingsView::QueueGo, base::Unretained(this), i), i));
      buttons_.push_back(button);
    }
    content_ = AddChildView(std::make_unique<views::View>());
    content_->SetBackground(views::CreateSolidBackground(kSurface));
    auto* content_layout = content_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
    layout->SetFlexForView(content_, 1);
    // The bar above the page: back and forward through the pages seen in this window, then the page's name.
    auto* toolbar = content_->AddChildView(std::make_unique<views::View>());
    toolbar->SetPreferredSize(gfx::Size(1, kToolbarHeight));
    auto* toolbar_layout = toolbar->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, 10, 8, 20), 12));
    toolbar_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    views::View* pill = arrows_ = toolbar->AddChildView(std::make_unique<views::View>());
    pill->SetBackground(views::CreateRoundedRectBackground(SkColorSetRGB(48, 48, 48), 18));
    pill->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
    auto make_arrow = [&](const gfx::VectorIcon& icon, const std::u16string& name, base::RepeatingClosure action) {
      auto button = std::make_unique<views::ImageButton>(std::move(action));
      button->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(icon, kText, 18));
      button->SetImageModel(views::Button::STATE_DISABLED, ui::ImageModel::FromVectorIcon(icon, SkColorSetRGB(92, 92, 92), 18));
      button->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
      button->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
      button->SetPreferredSize(gfx::Size(36, 36));
      button->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
      views::FocusRing::Install(button.get());
      button->GetViewAccessibility().SetName(name);
      return pill->AddChildView(std::move(button));
    };
    back_ = make_arrow(kKeyboardArrowLeftIcon, u"Back", base::BindRepeating(&SettingsView::GoBack, base::Unretained(this)));
    forward_ = make_arrow(kKeyboardArrowRightIcon, u"Forward", base::BindRepeating(&SettingsView::GoForward, base::Unretained(this)));
    title_ = toolbar->AddChildView(std::make_unique<views::Label>());
    title_->SetSubpixelRenderingEnabled(false);
    title_->SetEnabledColor(kText);
    title_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    title_->SetFontList(title_->font_list().DeriveWithSizeDelta(4).DeriveWithWeight(gfx::Font::Weight::BOLD));
    toolbar_layout->SetFlexForView(title_, 1);
    auto scroll = std::make_unique<views::ScrollView>();
    crescent::UseSubtleScrollBars(scroll.get(), kText);
    scroll->SetBackgroundColor(kSurface);
    scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
    scroll->SetUseContentsPreferredSize(true);  // the page is as tall as its groups; the window scrolls it
    auto contents = std::make_unique<SettingsBody>();
    contents->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(20, 20, 28, 20)));
    body_ = scroll->SetContents(std::move(contents));
    scroll_ = content_->AddChildView(std::move(scroll));
    content_layout->SetFlexForView(scroll_, 1);
    if (auto* manager = g_browser_process->profile_manager()) {
      manager_observation_.Observe(manager);
      attributes_observation_.Observe(&manager->GetProfileAttributesStorage());
      for (auto* profile : manager->GetLoadedProfiles()) ObserveProfile(profile);
    }
    default_browser_ = std::make_unique<DefaultBrowserStatus>(
        browser->GetProfile(),
        base::BindRepeating(&SettingsView::ShowDefaultBrowser, base::Unretained(this)));
    // A page below another (a Profile's own settings) starts with its parent behind it, so Back goes there.
    if (sub) history_.push_back({section, 0}), history_index_ = 0;
    // Observed before the first page is drawn: a window that opens on a Profile's page shows its search engine at once when the service
    // has already loaded (no change notice would come to replace "Loading…").
    if (auto* service = TemplateURLServiceFactory::GetForProfile(browser->GetProfile())) {
      search_observation_.Observe(service);
      service->Load();
    }
    Select(section, sub);
    if (browser_) picked_colours_.Note(ReadThemeSettings(ProfilePrefs()));
    // The theme cards (and Appearance's theme name) follow a theme saved while the window is open.
    user_themes_subscription_ = SubscribeUserThemes(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
      if (!view) return;
      if (view->theme_section_) view->theme_section_->ThemesChanged();
      else if (view->section_ == kPageAppearance) view->QueueSelect(kPageAppearance);
    }, weak_.GetWeakPtr()));
    file_keys_subscription_ = SubscribeFileKeymap(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
      if (view && view->section_ == kPageShortcuts) view->QueueSelect(kPageShortcuts);
    }, weak_.GetWeakPtr()));
    // And where a key comes from, or whether the file can be saved, may change without any key changing.
    if (auto* service = ConfigService::Get())
      shortcut_file_subscription_ = service->Subscribe(base::BindRepeating(&SettingsView::ShortcutFileChanged, weak_.GetWeakPtr()));
    if (auto* state = g_browser_process->local_state(); state && state->FindPreference(kShortcutOverrides)) {
      local_changes_.Init(state);
      local_changes_.Add(kShortcutOverrides, base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageShortcuts) view->QueueSelect(kPageShortcuts);
      }, weak_.GetWeakPtr()));
      for (const char* name : {kBlockAdsAndTrackersPref, kBlockCookieBannersPref}) {
        if (state->FindPreference(name)) {
          local_changes_.Add(name, base::BindRepeating([](base::WeakPtr<SettingsView> view) {
            if (view && view->section_ == kPagePrivacy) view->QueueSelect(kPagePrivacy);
          }, weak_.GetWeakPtr()));
        }
      }
      for (const char* name : {kSyncThemesPref, kSyncCustomizationsPref}) {
        if (!state->FindPreference(name)) continue;
        local_changes_.Add(name, base::BindRepeating([](base::WeakPtr<SettingsView> view) {
          if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
        }, weak_.GetWeakPtr()));
      }
      if (state->FindPreference(kAppIconStyle)) {
        local_changes_.Add(kAppIconStyle, base::BindRepeating([](base::WeakPtr<SettingsView> view) {
          if (view && view->section_ == kPageAppearance) view->QueueSelect(kPageAppearance);
        }, weak_.GetWeakPtr()));
      }
#if !BUILDFLAG(IS_WIN)
      // The switch of the control channel can be changed in another window of Settings too.
      if (state->FindPreference(kControlEnabledPref)) {
        local_changes_.Add(kControlEnabledPref, base::BindRepeating([](base::WeakPtr<SettingsView> view) {
          if (view && view->section_ == kPageAdvanced) view->QueueSelect(kPageAdvanced);
        }, weak_.GetWeakPtr()));
      }
#endif
      // "Run my programs" can be changed in another window of Settings, so the row here follows the pref.
      if (state->FindPreference(kProgramsAllowedPref)) {
        local_changes_.Add(kProgramsAllowedPref, base::BindRepeating([](base::WeakPtr<SettingsView> view) {
          if (view && view->section_ == kPageAdvanced) view->QueueSelect(kPageAdvanced);
        }, weak_.GetWeakPtr()));
      }
    }
  }
 public:
  // Takes the window to a page (after the dispatch that asked).
  void ShowPage(size_t section, size_t sub) { QueueGoSub(section, sub); }
  // Whether the window moves when it is dragged at `point` (in this view): the bar across the top, except its two arrows.
  bool InDragArea(const gfx::Point& point) const {
    return GetLocalBounds().Contains(point) && point.y() < kToolbarHeight &&
           !arrows_->GetLocalBounds().Contains(views::View::ConvertPointToTarget(this, arrows_.get(), point));
  }
 private:
  gfx::Size GetMinimumSize() const override { return gfx::Size(700, 480); }
  void AddedToWidget() override {
    if (!widget_observation_.IsObserving()) widget_observation_.Observe(GetWidget());
  }
  void OnWidgetActivationChanged(views::Widget*, bool active) override {
    if (content_ && scroll_) {
      content_->SetBackground(views::CreateSolidBackground(active ? kSurface : kSurfaceInactive));
      scroll_->SetBackgroundColor(active ? kSurface : kSurfaceInactive);
    }
    // Back from the system's default-browser dialog, or from changing the
    // default elsewhere.
    if (active && default_browser_) default_browser_->WindowActivated();
  }
  void OnWidgetDestroying(views::Widget*) override { widget_observation_.Reset(); }
  // Settings › General: whether Crescent is the default browser, with Make
  // Default when it isn't (crescent/default_browser.h).
  void DefaultBrowserRow() {
    auto* card = Card();
    auto* row = Row(card, u"");
    default_title_ = row->title();
    default_answer_shown_ = false;
    auto* button = row->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating([](base::WeakPtr<SettingsView> view) {
          if (view && view->default_browser_) view->default_browser_->MakeDefault();
        }, weak_.GetWeakPtr()), kMakeDefaultLabel));
    StyleButton(button);
    button->GetViewAccessibility().SetName(kMakeDefaultLabel);
    default_button_ = button;
    default_detail_ = Label(card, u"", true);
    ShowDefaultBrowser();
  }
  void ShowDefaultBrowser() {
    if (!default_title_ || !default_browser_) return;
    const DefaultBrowserText text = default_browser_->Text();
    // Screen readers hear what changed after the first answer, such as macOS
    // confirming the new default.
    const bool answered = default_browser_->check() != DefaultBrowserCheck::kChecking;
    const bool announce = default_answer_shown_ && (default_title_->GetText() != text.title ||
                                                    default_detail_->GetText() != text.detail);
    default_answer_shown_ = default_answer_shown_ || answered;
    default_title_->SetText(text.title);
    default_detail_->SetText(text.detail);
    default_button_->GetViewAccessibility().SetDescription(text.detail);
    if (announce) GetViewAccessibility().AnnouncePolitely(text.title + u". " + text.detail);
    // Make Default stays while a request is out (pressing it asks again), so
    // keyboard focus isn't lost while the system asks.
    if (default_button_->GetVisible() != text.offer) default_button_->SetVisible(text.offer);
  }
  void ObserveProfile(Profile* profile) {
    if (!profile->IsRegularProfile() || profile_observations_.IsObservingSource(profile)) return;
    saved_space_counts_.erase(profile->GetPath());
    profile_observations_.AddObservation(profile);
    const auto changed = base::BindRepeating(&SettingsView::QueueProfilesRefresh, weak_.GetWeakPtr());
    profile_pref_changes_.Observe(profile->GetPrefs(), {kWorkspaceRegistryPref, prefs::kProfileName}, changed);
    if (browser_ && profile == browser_->GetProfile()) {
      profile_pref_changes_.Observe(profile->GetPrefs(),
          {prefs::kDownloadDefaultDirectory, prefs::kSaveFileDefaultDirectory, prefs::kPromptForDownload}, changed);
      // settings.toml's state (a link, a mistake, a different file) changes what a row it sets may do, even when no preference changes.
      if (auto* service = ConfigService::Get(); service && !file_settings_subscription_)
        file_settings_subscription_ = service->Subscribe(base::BindRepeating(&SettingsView::QueueFileSettingsRefresh, weak_.GetWeakPtr()));
      profile_pref_changes_.Observe(profile->GetPrefs(), {kNewDocumentProvider, kConfluenceCreateURL, kAutomaticPiP, kSharedQuotes, kFolderPreviews, kSoundEffects, kReorderHaptics, kSidebarEdgeReveal, kPeekShiftClickPref, kPeekLeavingPinsPref, kPeekNewTabsPref, kPeekSizePref, kPeekDimPref, kTabSwitcherPref, kQuickWindowPref, kQuickWindowIdlePref, kQuickWindowHotkeyPref, kQuickWindowRememberSitePref, kQuickWindowSiteSpacesPref, kLinkRoutesPref, prefs::kRestoreOnStartup, kPageFramePref, kFavoriteColumnsPref, kDimUnloadedPref, kTabScalePref, kTabSpacingPref, kSidebarSidePref, kHideAiOverviewsPref}, changed);
      profile_pref_changes_.Observe(profile->GetPrefs(), {kAppearanceModePref, kThemePref, kThemeOptionsPref},
          base::BindRepeating(&SettingsView::ThemeChanged, weak_.GetWeakPtr()));
      // The card of blocking follows the blocker loading or unloading (it loads a moment after the Profile starts).
      blocking_available_ = SubscribeToContentBlockingAvailability(profile->GetOriginalProfile(), g_browser_process->local_state(),
                                                                   base::BindRepeating(&SettingsView::BlockingAvailabilityChanged, weak_.GetWeakPtr()));
      // Settings › Appearance › Default page zoom follows a change made
      // elsewhere (chrome://settings, another window's Settings).
      if (auto* zoom = profile->GetZoomLevelPrefs())
        default_zoom_changed_ = zoom->RegisterDefaultZoomLevelCallback(changed);
    }
  }
  void OnProfileAdded(Profile* profile) override {
    ObserveProfile(profile);
    QueueProfilesRefresh();
#if !BUILDFLAG(IS_WIN)
    CommandsMayDiffer();
#endif
  }
  void OnProfileAdded(const base::FilePath&) override { QueueProfilesRefresh(); }
  void OnProfileIsOmittedChanged(const base::FilePath&) override { QueueProfilesRefresh(); }
  void OnProfileNameChanged(const base::FilePath&, const std::u16string&) override { QueueProfilesRefresh(); }
  void OnProfileWasRemoved(const base::FilePath& path, const std::u16string&) override {
    saved_space_counts_.erase(path);
    QueueProfilesRefresh();
#if !BUILDFLAG(IS_WIN)
    CommandsMayDiffer();  // no words of it are waited for any more
#endif
  }
  void OnProfileWillBeDestroyed(Profile* profile) override {
    // Capture fresh in-memory state before asynchronous shutdown writes.
    saved_space_counts_[profile->GetPath()] = SettingsSpaceCount(profile->GetPrefs());
    profile_pref_changes_.Remove(profile->GetPrefs());
    if (browser_ && profile == browser_->GetProfile()) {
      default_zoom_changed_ = {};
      blocking_available_ = {};
    }
    profile_observations_.RemoveObservation(profile);
    QueueProfilesRefresh();
  }
  void OnProfileManagerDestroying() override {
    profile_pref_changes_.Clear();
    default_zoom_changed_ = {};
    blocking_available_ = {};
    profile_observations_.RemoveAllObservations();
    attributes_observation_.Reset();
    manager_observation_.Reset();
  }
  // The blocker loaded or unloaded: Privacy (the page with the two switches, or the line that says there is no blocker) is rebuilt if it is the page on show. The other pages
  // do not show it, and QueueProfilesRefresh does not rebuild Privacy, so a Privacy page opened before the blocker registered kept saying it was not available.
  void BlockingAvailabilityChanged() {
    if (BlockingAvailabilityRebuildsSection(section_)) QueueSelect(section_);
  }
  // Is the built-in blocker loaded and enabled in the Profile this Settings window belongs to?
  bool BlockerLoaded() const {
    return browser_ && ContentBlockingAvailable(browser_->GetProfile()->GetOriginalProfile());
  }
  bool DownloadsWritable() const {
    return CanSetDownloadLocation(ProfilePrefs(), prefs::kDownloadDefaultDirectory,
        prefs::kSaveFileDefaultDirectory, prefs::kPromptForDownload);
  }
  void SetDownloadFolder(const base::FilePath& path) {
    if (!browser_) return;
    SetDownloadLocation(ProfilePrefs(), prefs::kDownloadDefaultDirectory,
        prefs::kSaveFileDefaultDirectory, prefs::kPromptForDownload, path);
    QueueSelect(kPageProfiles);
  }
  void FileSelected(const ui::SelectedFileInfo& file, int) override {
    folder_dialog_ = nullptr;
    if (export_data_) {
      auto data = std::move(*export_data_);
      export_data_.reset();
      base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE,
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
          base::BindOnce([](base::FilePath path, std::string data) {
            // The destination is the person's own folder, not the Profile's.
            return crescent::SaveToUserPath(path, data);
          }, file.path(), std::move(data)),
          base::BindOnce([](base::WeakPtr<SettingsView> view, bool bookmarks, bool success) {
            if (!view) return;
            view->export_status_ = !success ? u"Export failed. Choose another destination and try again."
                                   : bookmarks ? u"Bookmarks exported." : u"Data exported.";
            view->QueueSelect(kPageAdvanced);
          }, weak_.GetWeakPtr(), export_bookmarks_));
      return;
    }
    SetDownloadFolder(file.path());
  }
  void FileSelectionCanceled() override {
    folder_dialog_ = nullptr;
    const bool exporting = export_data_.has_value();
    export_data_.reset();
    QueueSelect(exporting ? kPageAdvanced : kPageProfiles);
  }
  void ConfigureDocumentURL() {
    if (!browser_ || !GetWidget() || (document_dialog_ && !document_dialog_->IsClosed())) return;
    auto delegate = std::make_unique<DocumentURLDelegate>(browser_.get());
    auto* ptr = delegate.get();
    auto model = ui::DialogModel::Builder(std::move(delegate)).SetTitle(u"Confluence new page")
        .SetSubtitle(u"Paste the HTTPS new-page address for your Confluence workspace. It opens in this Profile.")
        .AddTextfield(kDocumentURLField, u"Creation URL", base::UTF8ToUTF16(ProfilePrefs()->GetString(kConfluenceCreateURL)),
            ui::DialogModelTextfield::Params().SetAccessibleName(u"Confluence creation URL"))
        .AddParagraph(ui::DialogModelLabel(u"Enter a valid HTTPS address without a username or password."), u"", kDocumentURLError)
        .AddOkButton(base::BindRepeating(&DocumentURLDelegate::Accept, base::Unretained(ptr)), ui::DialogModel::Button::Params().SetLabel(u"Save"))
        .AddCancelButton(base::DoNothing()).Build();
    model->SetVisible(kDocumentURLError, false);
    document_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  // The Profile's Spaces as (id, name), in the registry's order.
  std::vector<std::pair<std::string, std::u16string>> SpaceNames() const {
    std::vector<std::pair<std::string, std::u16string>> spaces;
    auto* prefs = ProfilePrefs();
    const base::ListValue* records = prefs ? prefs->GetDict(kWorkspaceRegistryPref).FindList("spaces") : nullptr;
    if (!records) return spaces;
    for (const auto& value : *records) {
      const auto* record = value.GetIfDict();
      const std::string* id = record ? record->FindString("id") : nullptr;
      const std::string* name = record ? record->FindString("name") : nullptr;
      if (id && name) spaces.emplace_back(*id, base::UTF8ToUTF16(*name));
    }
    return spaces;
  }
  // Link routing (crescent/link_routing.h): rules that send links from other
  // apps to a Space, in the order they are asked. First the rules of rules.toml
  // that set a Space (read-only; crescent/rules_file.h), then the rules of
  // links.toml that apply to this Profile (read-only;
  // crescent/link_file_routes.h), then the Profile's own, each with Remove;
  // then Add Rule…, what is wrong in the two files for this Profile, Open
  // links.toml, and Copy as Rules.
  void LinkRoutes() {
    auto* prefs = ProfilePrefs();
    const auto spaces = SpaceNames();
    if (!prefs) return;
    std::vector<config::SpaceName> space_names;
    for (const auto& [id, name] : spaces) space_names.push_back({id, base::UTF16ToUTF8(name)});
    auto& file = LinkFileRoutes::Get();
    auto& rules = RulesFile::Get();
    if (!link_file_subscription_)
      link_file_subscription_ = file.Subscribe(base::BindRepeating(&SettingsView::QueueProfilesRefresh, weak_.GetWeakPtr()));
    if (!rules_file_subscription_)
      rules_file_subscription_ = rules.Subscribe(base::BindRepeating(&SettingsView::QueueProfilesRefresh, weak_.GetWeakPtr()));
    Profile* profile = browser_ ? browser_->GetProfile() : nullptr;
    const std::string profile_name = profile ? LinkRouteProfileName(profile) : std::string();
    const auto links = file.ForProfile(browser_ ? LinkRouteProfileName(browser_->GetProfile()) : std::string(), space_names);
    const auto page = BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), links, space_names, prefs->GetList(kLinkRoutesPref),
                                          WritableSetting(prefs, kLinkRoutesPref, base::Value::Type::LIST));
    // A Private window has no rules (crescent/rules_browser.h).
    const bool with_rules = RulesApplyTo(profile);
    const std::vector<RuleRouteRow> rule_rows = with_rules ? RuleRouteRows(rules.rules(), profile_name) : std::vector<RuleRouteRow>();
    std::vector<std::u16string> rule_warnings;
    if (with_rules) {
      if (auto* service = ConfigService::Get()) {
        for (const char* name : {config::kRulesFileName, config::kLocalRulesFileName}) {
          const config::FileStatus* status = service->status(name);
          if (!status) continue;
          if (status->state == config::FileState::kError || status->state == config::FileState::kUnreadable ||
              status->state == config::FileState::kTooLarge) {
            rule_warnings.push_back(base::UTF8ToUTF16(config::SummarizeStatus({*status}).text + "; the last rules that read cleanly are still used"));
          }
          for (const std::string& line : status->warnings) rule_warnings.push_back(base::UTF8ToUTF16(std::string(name) + ": " + line));
          if (status->more_warnings > 0)
            rule_warnings.push_back(base::StrCat({u"(and ", base::NumberToString16(status->more_warnings), u" more)"}));
        }
      }
      for (const std::string& note : RuleNotesFor(profile)) rule_warnings.push_back(base::UTF8ToUTF16("rules.toml: " + note));
    }
    // A Profile without Spaces has nothing to route to and, with no file rule to explain, no card.
    if (spaces.empty() && rule_rows.empty() && rule_warnings.empty() && page.from_file.empty() && page.warnings.empty()) return;
    Header(u"Link Routing");
    auto* card = Card();
    for (const auto& row : rule_rows) {
      Label(card, row.text);
      Label(card, row.source, true);
    }
    for (const auto& row : page.from_file) {
      Label(card, row.text);
      Label(card, base::StrCat({u"links.toml: route ", base::NumberToString16(row.number)}), true);
    }
    for (const auto& row : page.own) {
      if (row.removable) {
        Action(card, row.text, u"Remove", base::BindRepeating(&SettingsView::RemoveLinkRoute, weak_.GetWeakPtr(), row.route));
      } else {
        Label(card, row.text);
      }
    }
    if (page.empty() && rule_rows.empty()) Label(card, u"No rules yet.", true);
    if (page.can_add)
      Action(card, u"Send links from other apps to a Space", u"Add Rule…",
             base::BindRepeating(&SettingsView::AddLinkRoute, weak_.GetWeakPtr()));
    for (const std::u16string& warning : rule_warnings) Label(card, warning, true);
    for (const std::u16string& warning : page.warnings) Label(card, warning, true);
    auto* open = Action(card, u"Rules for every Profile, written in a file.", u"Open links.toml",
                        base::BindRepeating(&SettingsView::OpenLinksFile, weak_.GetWeakPtr()));
    auto* service = ConfigService::Get();
    open->SetEnabled(service && !service->config_folder().empty());
    if (with_rules && !file.routes().empty()) {
      std::string text;
      const std::u16string why = LinkRulesText(&text);
      auto* copy = Action(card, u"Copy links.toml as text for rules.toml, then take its routes out of links.toml.", u"Copy as Rules",
                          base::BindRepeating(&SettingsView::CopyLinksAsRules, weak_.GetWeakPtr()));
      copy->SetEnabled(why.empty());
      if (!why.empty()) Label(card, why, true);
    }
    Label(card,
          u"The rules of rules.toml come first, then those of links.toml, then yours. The first rule that matches wins, even with Little Crescent off. Other links "
          u"open in Little Crescent.",
          true);
  }
  // The rules that links.toml amounts to, into `text`; or why none are given. Nothing is read or written: the routes are the ones the service last read.
  std::u16string LinkRulesText(std::string* text) {
    auto* service = ConfigService::Get();
    const config::LinksResolved* links = service ? service->links_resolved() : nullptr;
    if (!links) return u"links.toml is not read yet.";
    if (const std::string& problem = LinkFileRoutes::Get().file_problem(); !problem.empty()) return base::UTF8ToUTF16(problem);
    if (std::u16string why = WhyLinksCannotBeCopied(); !why.empty()) return why;
    config::LinksAsRulesText rules = config::LinksAsRules(*links, FileRouteNormalizer());
    if (!rules.ok) return base::UTF8ToUTF16(rules.problem);
    *text = std::move(rules.text);
    return std::u16string();
  }
  // Settings > Links > Copy as Rules: a person's click puts the text on the clipboard. No file is written.
  void CopyLinksAsRules() {
    // Asked again: the file or a Space's name may have changed since the button was drawn.
    std::string text;
    if (!LinkRulesText(&text).empty()) {
      QueueProfilesRefresh();
      return;
    }
    ui::ScopedClipboardWriter(ui::ClipboardBuffer::kCopyPaste).WriteText(base::UTF8ToUTF16(text));
    GetViewAccessibility().AnnouncePolitely(u"Copied as rules");
  }
  // Settings > Links > Open links.toml: the file in its editor when it exists, else the config folder in the file manager. Nothing is created here but the empty
  // folder (the same as Open config folder): a links.toml is written by the person, never by Settings.
  void OpenLinksFile() {
    auto* service = ConfigService::Get();
    if (!service || service->config_folder().empty() || !browser_) return;
    const config::FileStatus* status = service->status(config::kLinksFileName);
    if (!status || status->state == config::FileState::kMissing) {
      OpenConfigFolder();
      return;
    }
    Profile* profile = browser_->GetProfile();
    const base::FilePath file = service->config_folder().AppendASCII(config::kLinksFileName);
    platform_util::OpenItem(profile, file, platform_util::OPEN_FILE,
                            base::BindOnce(
                                [](base::WeakPtr<SettingsView> view, base::FilePath file, platform_util::OpenOperationResult result) {
                                  // No editor for .toml files on this computer: show the file instead.
                                  if (view && view->browser_ && result != platform_util::OPEN_SUCCEEDED)
                                    platform_util::ShowItemInFolder(view->browser_->GetProfile(), file);
                                },
                                weak_.GetWeakPtr(), file));
  }
  // Quick Window › a Space for each site: mark the last explicit destination
  // when the same site opens the picker again.
  void QuickWindowSites(views::View* card) {
    auto* prefs = ProfilePrefs();
    if (!prefs) return;
    Bool(card, u"Remember the last Space I picked for each site", prefs, kQuickWindowRememberSitePref);
    const size_t remembered = ReadSiteSpaces(prefs->GetList(kQuickWindowSiteSpacesPref)).size();
    if (remembered > 0 && WritableSetting(prefs, kQuickWindowSiteSpacesPref, base::Value::Type::LIST)) {
      Action(card, base::StrCat({base::NumberToString16(remembered), remembered == 1 ? u" site remembered" : u" sites remembered"}),
             u"Forget All", base::BindRepeating(&SettingsView::ForgetSiteSpaces, weak_.GetWeakPtr()));
    }
    Label(card, u"Use the arrow beside “Open in” to pick a Space. The menu marks your last choice for that site.", true);
  }
  void ForgetSiteSpaces() {
    auto* prefs = ProfilePrefs();
    if (prefs && WritableSetting(prefs, kQuickWindowSiteSpacesPref, base::Value::Type::LIST))
      prefs->SetList(kQuickWindowSiteSpacesPref, base::ListValue());
  }
  void RemoveLinkRoute(const LinkRoute& route) {
    auto* prefs = ProfilePrefs();
    if (!prefs || !WritableSetting(prefs, kLinkRoutesPref, base::Value::Type::LIST)) return;
    // By the rule itself, not its row: the list may have changed since. Only the Profile's own list is changed; a rule of links.toml that reads the same stays.
    auto without = OwnRoutesWithout(prefs->GetList(kLinkRoutesPref), route);
    if (!without) return;
    prefs->SetList(kLinkRoutesPref, std::move(*without));
  }
  void AddLinkRoute() {
    if (!browser_ || !GetWidget() || (route_dialog_ && !route_dialog_->IsClosed())) return;
    const auto spaces = SpaceNames();
    if (spaces.empty()) return;
    std::vector<std::string> ids;
    std::vector<ui::SimpleComboboxModel::Item> names;
    for (const auto& [id, name] : spaces) {
      ids.push_back(id);
      names.emplace_back(name);
    }
    std::vector<ui::SimpleComboboxModel::Item> kinds;
    kinds.emplace_back(u"Link contains");
    kinds.emplace_back(u"Site is");
    auto delegate = std::make_unique<AddLinkRouteDelegate>(browser_.get(), std::move(ids));
    auto* ptr = delegate.get();
    auto model = ui::DialogModel::Builder(std::move(delegate)).SetTitle(u"Add Link Routing Rule")
        .SetSubtitle(u"Links from other apps that match open as a tab in this Space.")
        .AddCombobox(kRouteMatchField, u"When", std::make_unique<ui::SimpleComboboxModel>(std::move(kinds)),
            ui::DialogModelCombobox::Params().SetAccessibleName(u"Match"))
        .AddTextfield(kRoutePatternField, u"Text or site", u"",
            ui::DialogModelTextfield::Params().SetAccessibleName(u"Text or site"))
        .AddCombobox(kRouteSpaceField, u"Open in", std::make_unique<ui::SimpleComboboxModel>(std::move(names)),
            ui::DialogModelCombobox::Params().SetAccessibleName(u"Space"))
        .AddParagraph(ui::DialogModelLabel(u"Enter some text, or a site such as github.com."), u"", kRouteError)
        .AddOkButton(base::BindRepeating(&AddLinkRouteDelegate::Accept, base::Unretained(ptr)),
            ui::DialogModel::Button::Params().SetLabel(u"Add"))
        .AddCancelButton(base::DoNothing())
        .SetInitiallyFocusedField(kRoutePatternField)
        .Build();
    model->SetVisible(kRouteError, false);
    route_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  void NewDocumentControls(views::View* card) {
    Choice(card, u"New documents", kNewDocumentProvider,
        {u"None", u"Confluence Page", u"Google Doc", u"Notion Page", u"Word Doc"}, {0,1,2,3,4});
    auto* row = Row(card, u"Create in this Profile");
    auto* button = row->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
          if (browser) CreateDocument(browser.get());
        }, browser_), u"New Document"));
    StyleButton(button);
    button->SetEnabled(CanCreateDocument(browser_.get()));
    if (ProfilePrefs()->GetInteger(kNewDocumentProvider) == 1)
      Action(card, u"Confluence workspace", u"Configure…", base::BindRepeating(&SettingsView::ConfigureDocumentURL, weak_.GetWeakPtr()));
  }
  void ResetTranslationPrompts() {
    if (!browser_ || !GetWidget() || (translation_dialog_ && !translation_dialog_->IsClosed())) return;
    auto model = ui::DialogModel::Builder().SetTitle(u"Reset translated-site prompts?")
        .AddParagraph(ui::DialogModelLabel(u"Sites marked Never translate can offer translation again. Language choices, browsing history and logins are kept."))
        .AddOkButton(base::BindOnce([](base::WeakPtr<SettingsView> view) {
          if (!view || !view->browser_) return;
          const bool ok = ResetTranslatedSitePrompts(view->ProfilePrefs(), translate::prefs::kPrefNeverPromptSitesWithTime,
              translate::TranslatePrefs::kPrefNeverPromptSitesDeprecated);
          view->translation_status_ = ok ? u"Translated-site prompts reset." : u"Translation settings are managed and could not be reset.";
          view->QueueSelect(kPageAdvanced);
        }, weak_.GetWeakPtr()), ui::DialogModel::Button::Params().SetLabel(u"Reset"))
        .AddCancelButton(base::DoNothing()).Build();
    translation_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  void ExportData() { Export(false); }
  void ExportBookmarks() { Export(true); }
  // Export Data (a Crescent export) or Export Bookmarks (a bookmarks file
  // made from it, crescent/crescent_export.h).
  void Export(bool bookmarks) {
    if (!browser_ || !GetWidget() || folder_dialog_) return;
    if (!SettingsSpaceCount(ProfilePrefs())) {
      export_status_ = u"Saved organization is malformed. No export was written.";
      QueueSelect(kPageAdvanced);
      return;
    }
    // The Archive is read from Recently Closed, which loads its file when first asked.
    if (!bookmarks && browser_ && !ArchiveReady(browser_.get())) {
      export_status_ = u"Closed tabs are still loading. Try Export Data again in a moment.";
      QueueSelect(kPageAdvanced);
      return;
    }
    base::DictValue data = BuildExportData(browser_.get());
    export_bookmarks_ = bookmarks;
    if (bookmarks) export_data_ = ExportBookmarksHtml(data);
    else export_data_ = base::WriteJsonWithOptions(data, base::JSONWriter::OPTIONS_PRETTY_PRINT);
    if (!export_data_) return;
    folder_dialog_ = ui::SelectFileDialog::Create(this, std::make_unique<ChromeSelectFilePolicy>(browser_->GetTabStripModel()->GetActiveWebContents()));
    auto dialog = folder_dialog_;
    dialog->SelectFile(ui::SelectFileDialog::SELECT_SAVEAS_FILE, bookmarks ? u"Export Bookmarks" : u"Export Crescent Data",
        DownloadPrefs::GetDefaultDownloadDirectory().AppendASCII(bookmarks ? "Crescent Bookmarks.html" : "Crescent Data.json"),
        nullptr, 0, bookmarks ? FILE_PATH_LITERAL("html") : FILE_PATH_LITERAL("json"), GetWidget()->GetNativeWindow(), nullptr);
  }
  void DownloadChoice(int choice, const base::FilePath& displayed_path) {
    if (!browser_ || folder_dialog_ || !DownloadsWritable()) return;
    if (choice == 0) {
      SetDownloadFolder(DownloadPrefs::GetDefaultDownloadDirectory());
    } else if (choice == 3) {
      SetDownloadFolder(displayed_path);
    } else if (choice == 2) {
      SetDownloadAsk(ProfilePrefs(), prefs::kDownloadDefaultDirectory,
          prefs::kSaveFileDefaultDirectory, prefs::kPromptForDownload);
      QueueSelect(kPageProfiles);
    } else if (choice == 1) {
      auto* contents = browser_->GetTabStripModel()->GetActiveWebContents();
      if (!contents || !GetWidget()) return;
      folder_dialog_ = ui::SelectFileDialog::Create(this,
          std::make_unique<ChromeSelectFilePolicy>(contents));
      auto dialog = folder_dialog_;  // SelectFile may synchronously finish.
      dialog->SelectFile(ui::SelectFileDialog::SELECT_FOLDER, u"Download location",
          ProfilePrefs()->GetFilePath(prefs::kDownloadDefaultDirectory), nullptr, 0,
          base::FilePath::StringType(), GetWidget()->GetNativeWindow(), nullptr);
    }
  }
  void DownloadLocation(views::View* card) {
    auto* prefs = ProfilePrefs();
    const auto path = prefs->GetFilePath(prefs::kDownloadDefaultDirectory);
    const bool custom = path != DownloadPrefs::GetDefaultDownloadDirectory();
    std::vector<std::u16string> items;
    items.emplace_back(u"Downloads"); items.emplace_back(u"Other…");
    items.emplace_back(u"Ask every time");
    if (custom) items.emplace_back(path.BaseName().LossyDisplayName());
    auto* box = Popup(Row(card, u"Download location"), u"Download location", std::move(items),
                      static_cast<size_t>(prefs->GetBoolean(prefs::kPromptForDownload) ? 2 : custom ? 3 : 0),
                      base::BindRepeating([](base::WeakPtr<SettingsView> view, base::FilePath displayed_path, size_t index) {
                        if (view) view->DownloadChoice(static_cast<int>(index), displayed_path);
                      }, weak_.GetWeakPtr(), path));
    box->SetEnabledLook(DownloadsWritable() && !folder_dialog_);
    box->SetTooltipText(path.LossyDisplayName());
  }
  void RenameProfile() {
    if (!browser_ || !GetWidget() || (rename_dialog_ && !rename_dialog_->IsClosed())) return;
    auto delegate = std::make_unique<RenameProfileDelegate>(browser_.get(),
        base::BindRepeating(&SettingsView::QueueSelect, weak_.GetWeakPtr(), kPageProfiles));
    auto* ptr = delegate.get();
    auto model = ui::DialogModel::Builder(std::move(delegate)).SetTitle(u"Rename Profile")
        .SetSubtitle(u"Use 1–256 characters. The Profile’s tabs, Spaces and browsing data stay together.")
        .AddTextfield(kProfileNameField, u"Name", LocalProfileDisplayName(browser_->GetProfile()),
            ui::DialogModelTextfield::Params().SetAccessibleName(u"Profile name"))
        .AddOkButton(base::BindRepeating(&RenameProfileDelegate::Accept, base::Unretained(ptr)),
            ui::DialogModel::Button::Params().SetLabel(u"Save"))
        .AddCancelButton(base::DoNothing()).SetInitiallyFocusedField(kProfileNameField).Build();
    rename_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  void OnTemplateURLServiceChanged() override {
    QueueProfilesRefresh();
  }
  // settings.toml changed state or value: the page that has its rows (Privacy has the browser-wide switches) is drawn again too. The other notifications
  // (Spaces, the search engine list) do not touch Privacy.
  void QueueFileSettingsRefresh() {
    general_refresh_wanted_ = true;
    QueueProfilesRefresh();
  }
  void QueueProfilesRefresh() {
    // Service notifications may arrive during a combobox callback. Keep its
    // view alive through dispatch and do not override a later page selection.
    if (profiles_refresh_pending_) return;
    profiles_refresh_pending_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<SettingsView> view) {
          if (!view) return;
          view->profiles_refresh_pending_ = false;
          const bool general = std::exchange(view->general_refresh_wanted_, false);
          // A separate native sheet stays open while another same-Profile
          // window or policy changes this preference. Resolve its child afresh.
          if (view->previews_dialog_ && !view->previews_dialog_->IsClosed()) {
            auto* content = view->previews_dialog_->GetContentsView();
            auto* toggle = content ? static_cast<views::ToggleButton*>(content->GetViewByID(2199)) : nullptr;
            if (toggle) {
              toggle->SetIsOn(LocalFeatureEnabled(view->ProfilePrefs(), kFolderPreviews));
              toggle->SetEnabled(WritableSetting(view->ProfilePrefs(), kFolderPreviews, base::Value::Type::BOOLEAN));
            }
          }
          // The Privacy page has the blocking switches, which settings.toml may set. The pages that show Profile settings, link rules, the theme or the files' own state follow them.
          if ((general && view->section_ == kPagePrivacy) || view->section_ == kPageTabs || view->section_ == kPageProfiles || view->section_ == kPageLinks ||
              view->section_ == kPageAppearance || view->section_ == kPageAdvanced)
            view->Select(view->section_, view->sub_, /*record=*/false);
        }, weak_.GetWeakPtr()));
  }
  void OnTemplateURLServiceShuttingDown() override {
    search_observation_.Reset();
  }
  void SearchEngine(views::View* card) {
    auto* service = browser_ && search_observation_.IsObserving()
        ? TemplateURLServiceFactory::GetForProfile(browser_->GetProfile()) : nullptr;
    if (!service || !service->loaded()) {
      Label(Row(card, u"Default search engine"), u"Loading…", true);
      return;
    }
    std::vector<std::u16string> items;
    std::vector<std::string> ids;
    std::optional<size_t> selected;
    const auto* current = service->GetDefaultSearchProvider();
    bool editable = false;
    for (const auto& entry : service->GetTemplateURLs()) {
      const auto* engine = entry.get();
      const bool can_select = service->CanMakeDefault(engine);
      if (engine != current && !can_select) continue;
      if (engine == current) selected = ids.size();
      editable |= can_select;
      items.emplace_back(engine->short_name());
      ids.push_back(engine->sync_guid());
    }
    if (items.empty()) {
      Label(Row(card, u"Default search engine"), u"Unavailable", true);
      return;
    }
    auto* box = Popup(Row(card, u"Default search engine"), u"Default search engine", std::move(items), selected,
        base::BindRepeating(
            [](base::WeakPtr<SettingsView> view, std::vector<std::string> ids, size_t index) {
              if (!view || !view->browser_ || !view->search_observation_.IsObserving()) return;
              if (index >= ids.size()) return;
              auto* service = TemplateURLServiceFactory::GetForProfile(view->browser_->GetProfile());
              if (!service || !service->loaded()) return;
              // Store stable IDs, never engine pointers across asynchronous edits.
              auto* engine = service->GetTemplateURLForGUID(ids[index]);
              if (engine && service->CanMakeDefault(engine))
                service->SetUserSelectedDefaultSearchProvider(engine);
            }, weak_.GetWeakPtr(), std::move(ids)));
    box->SetEnabledLook(editable);
  }
  // The engine a private window searches with, by keyword; "Same as the default" is none.
  void PrivateSearchEngine(views::View* card) {
    auto* service = browser_ && search_observation_.IsObserving()
        ? TemplateURLServiceFactory::GetForProfile(browser_->GetProfile()) : nullptr;
    auto* prefs = ProfilePrefs();
    if (!service || !service->loaded() || !prefs || !prefs->FindPreference(kPrivateEnginePref)) return;
    std::vector<std::u16string> items{u"Same as the default"};
    std::vector<std::string> keywords{""};
    std::optional<size_t> selected = 0;
    bool selected_is_named = false;
    const std::string current = prefs->GetString(kPrivateEnginePref);
    for (const auto& entry : service->GetTemplateURLs()) {
      const auto* engine = entry.get();
      if (engine->is_ask_type() || engine->type() == TemplateURL::OMNIBOX_API_EXTENSION ||
          engine->starter_pack_id() != template_url_starter_pack_data::StarterPackId{} ||
          !engine->SupportsReplacement(service->search_terms_data()) || engine->keyword().empty()) {
        continue;
      }
      const std::string keyword = base::UTF16ToUTF8(engine->keyword());
      if (keyword == current) {
        selected = keywords.size();
        selected_is_named = true;
      }
      items.emplace_back(engine->short_name());
      keywords.push_back(keyword);
    }
    auto* box = Popup(Row(card, u"Search in private windows"), u"Search in private windows", std::move(items), selected,
        base::BindRepeating(
            [](base::WeakPtr<SettingsView> view, std::vector<std::string> keywords, size_t index) {
              if (!view || !view->ProfilePrefs()) return;
              if (index >= keywords.size()) return;
              // The file's line when it sets the key, else the Profile's own value.
              view->ChangeSetting(view->ProfilePrefs(), kPrivateEnginePref, config::PrefValue::String(keywords[index]));
            }, weak_.GetWeakPtr(), std::move(keywords)));
    box->SetEnabledLook(WritableSetting(prefs, kPrivateEnginePref, base::Value::Type::STRING));
    // Set in settings.toml: the file's value for every Profile, and the control changes that one line of it.
    const FileSettings::RowState file_row = FileSettings::Get().Row(kPrivateEnginePref, prefs);
    if (file_row.file_controlled) box->SetEnabledLook(file_row.writable && prefs->FindPreference(kPrivateEnginePref)->GetType() == base::Value::Type::STRING);
    // The file names an engine this Profile does not have: the searches use the default engine, and this says so (the log has it once).
    unknown_private_engine_.clear();
    if (file_row.in_file && !current.empty() && !selected_is_named) {
      unknown_private_engine_ = FileSettings::UnknownPrivateEngineNote(current);
    }
    AddFileNote(card, kPrivateEnginePref);
  }
  PrefService* ProfilePrefs() const {
    return browser_ ? browser_->GetProfile()->GetPrefs() : nullptr;
  }
  // The preferences a covered setting is kept in: the browser's Local State for a browser-wide one (blocking ads, trackers and cookie banners:
  // crescent/content_blocking_policy.h), else the Profile's.
  PrefService* PrefsFor(const char* key) const {
    const config::SettingSpec* spec = config::FindSettingByPref(key);
    return spec && spec->scope == config::SettingScope::kLocalState ? g_browser_process->local_state() : ProfilePrefs();
  }
  // Text on a page, by where it goes. On the page itself: a section header (bold, above a group) or, muted, a footnote (small, under a group). In a group: a title row, or,
  // muted and after a row, that row's subtitle (small, under its title). In a row: the row's subtitle. Anywhere else: a plain label.
  views::Label* Label(views::View* parent, const std::u16string& text, bool muted = false) {
    if (parent == body_) return PageLabel(text, muted);
    if (views::AsViewClass<SettingsGroup>(parent)) {
      if (muted && !parent->children().empty()) {
        if (auto* last = views::AsViewClass<SettingsRow>(parent->children().back())) {
          if (auto* subtitle = last->AddSubtitle(text)) return subtitle;
        }
      }
      auto* label = Row(parent, text)->title();
      if (muted) label->SetEnabledColor(kMuted);
      return label;
    }
    if (auto* row = views::AsViewClass<SettingsRow>(parent)) {
      if (muted) {
        if (auto* subtitle = row->AddSubtitle(text)) return subtitle;
      }
    }
    auto* label = parent->AddChildView(std::make_unique<views::Label>(text));
    StyleLabel(label, muted ? kMuted : kText, 0);
    return label;
  }
  // A status line of its own: a row of muted text, never the subtitle of the row before it (which may be a device).
  void Note(views::View* card, const std::u16string& text) { Row(card, text)->title()->SetEnabledColor(kMuted); }
  // A section header above a group, or a footnote under one.
  views::Label* PageLabel(const std::u16string& text, bool muted) {
    auto* label = body_->AddChildView(std::make_unique<views::Label>(text));
    if (muted) {
      StylePageFootnote(label);
    } else {
      StylePageHeader(label, body_->children().size() == 1);
      last_header_ = label;
    }
    return label;
  }
  views::Label* Header(const std::u16string& text) { return PageLabel(text, false); }
  void Gap(int height) { body_->AddChildView(std::make_unique<views::View>())->SetPreferredSize(gfx::Size(1, height)); }
  // Small buttons right-aligned just under the group before them: {text, accessible name, action}.
  struct BelowButton {
    std::u16string text;
    std::u16string name;
    base::RepeatingClosure action;
  };
  void ButtonsBelow(std::vector<BelowButton> items) {
    auto* row = body_->AddChildView(std::make_unique<views::View>());
    auto* layout = row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, 0, 0, 0), 8));
    layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
    for (auto& item : items) {
      auto* button = row->AddChildView(std::make_unique<views::LabelButton>(std::move(item.action), item.text));
      StyleButton(button);
      button->GetViewAccessibility().SetName(item.name.empty() ? item.text : item.name);
    }
  }
  // Snapshots (docs/page-snapshots.md section 6): the space they may take, what they take now, each one with its size (so sizes can be
  // observed), and Delete All. Kept on this Mac, with no telemetry.
  void SnapshotsCard() {
    Header(u"Snapshots");
    auto* card = Card();
    Choice(card, u"Space for snapshots", kSnapshotLimitPref, {u"5 GB", u"10 GB", u"20 GB (default)", u"50 GB", u"100 GB", u"No limit"},
           {5, 10, 20, 50, 100, 0});
    snapshot_usage_.SetView(Label(card, u"Counting snapshots…", true));
    auto* list = card->AddChildView(std::make_unique<SettingsGroup>(/*filled=*/false));
    snapshot_list_.SetView(list);
    if (confirm_delete_snapshots_) {
      Action(card, u"Delete every snapshot in this Profile? Their tabs stay, and can still open the live page.", u"Delete All",
             base::BindRepeating(&SettingsView::DeleteAllSnapshots, weak_.GetWeakPtr()));
      Action(card, u"", u"Cancel", base::BindRepeating([](base::WeakPtr<SettingsView> view) {
               if (!view) return;
               view->confirm_delete_snapshots_ = false;
               view->QueueSelect(kPageAdvanced);
             }, weak_.GetWeakPtr()));
    } else {
      Action(card, u"Snapshots are kept on this computer", u"Delete All Snapshots…", base::BindRepeating([](base::WeakPtr<SettingsView> view) {
               if (!view) return;
               view->confirm_delete_snapshots_ = true;
               view->QueueSelect(kPageAdvanced);
             }, weak_.GetWeakPtr()));
    }
    // Only the latest listing fills the card: an earlier one still on its way (the card was rebuilt meanwhile) is dropped.
    // What was listed last is shown at once; the disk is read again only when a page is opened or a snapshot was deleted.
    if (snapshots_loaded_) FillSnapshotList();
    if (snapshots_loaded_ && !snapshots_stale_) return;
    const int listing = ++snapshot_listing_;
    if (browser_) ListSnapshots(browser_->GetProfile(), base::BindOnce(&SettingsView::SnapshotsListed, weak_.GetWeakPtr(), listing));
  }
  void SnapshotsListed(int listing_id, SnapshotListing listing) {
    if (listing_id != snapshot_listing_) return;
    snapshots_ = std::move(listing);
    snapshots_loaded_ = true;
    snapshots_stale_ = false;
    FillSnapshotList();
  }
  // Every snapshot can be deleted here: 30 at a time, with Show More for the next 30.
  void FillSnapshotList() {
    auto* usage = static_cast<views::Label*>(snapshot_usage_.view());
    views::View* list = snapshot_list_.view();
    if (!usage || !list) return;
    const SnapshotListing& listing = snapshots_;
    list->RemoveAllChildViews();
    const size_t count = listing.entries.size();
#if BUILDFLAG(IS_WIN)
    const std::u16string key = CurrentShortcutText(browser_.get(), kTakeSnapshotCommand);
    const std::u16string none = key.empty() ? u"No snapshots yet. Take one from the Command Bar." : u"No snapshots yet. Take one with " + key + u".";
#else
    const std::u16string none = u"No snapshots yet. Take one with Shift-Command-D.";
#endif
    std::u16string text = count == 0 ? none
                                     : base::UTF8ToUTF16(SnapshotBytesText(listing.used)) + u" in " + base::NumberToString16(count) +
                                           (count == 1 ? u" snapshot." : u" snapshots.");
    text += u" Snapshots always leave 5 GB of the disk free.";
    usage->SetText(text);
    for (size_t i = 0; i < count && i < snapshots_shown_; ++i) {
      const SnapshotEntry& e = listing.entries[i];
      std::u16string line = base::UTF8ToUTF16(e.title.empty() ? e.url : e.title);
      if (!e.site.empty()) line += u" · " + base::UTF8ToUTF16(e.site);
      line += u" · " + base::UTF8ToUTF16(SnapshotBytesText(e.bytes));
      if (e.mode == "reader") line += u" · Reader";
      Action(list, line, u"Delete", base::BindRepeating(&SettingsView::DeleteSnapshot, weak_.GetWeakPtr(), e.id));
    }
    if (count > snapshots_shown_) {
      Action(list, u"and " + base::NumberToString16(count - snapshots_shown_) + u" more", u"Show More",
             base::BindRepeating([](base::WeakPtr<SettingsView> view) {
               if (!view) return;
               view->snapshots_shown_ += kSnapshotsPage;
               // After the button's own dispatch returns: the list it is in is rebuilt.
               base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                   base::BindOnce(&SettingsView::FillSnapshotList, view));
             }, weak_.GetWeakPtr()));
    }
    list->InvalidateLayout();
    if (body_) body_->InvalidateLayout();
    InvalidateLayout();
  }
  void DeleteSnapshot(std::string id) {
    if (!browser_) return;
    snapshots_stale_ = true;
    DeleteSnapshots(browser_->GetProfile(), {std::move(id)}, false, base::BindOnce([](base::WeakPtr<SettingsView> view) {
                      if (view && view->section_ == kPageAdvanced) view->QueueSelect(kPageAdvanced);
                    }, weak_.GetWeakPtr()));
  }
  void DeleteAllSnapshots() {
    if (!browser_) return;
    confirm_delete_snapshots_ = false;
    snapshots_stale_ = true;
    DeleteSnapshots(browser_->GetProfile(), {}, true, base::BindOnce([](base::WeakPtr<SettingsView> view) {
                      if (view && view->section_ == kPageAdvanced) view->QueueSelect(kPageAdvanced);
                    }, weak_.GetWeakPtr()));
  }
  // A group on the page. Two groups with no header between them are a gap apart.
  views::View* Card() {
    if (!body_->children().empty() && body_->children().back() != last_header_) Gap(18);
    return body_->AddChildView(std::make_unique<SettingsGroup>());
  }
  SettingsRow* Row(views::View* card, const std::u16string& text) {
    return card->AddChildView(std::make_unique<SettingsRow>(true, text));
  }
  // A row with no title, for controls of its own (a Profile's logo tiles, a field).
  SettingsRow* Item(views::View* card) {
    return card->AddChildView(std::make_unique<SettingsRow>(false, std::u16string()));
  }
  PopupValue* Popup(views::View* row, const std::u16string& name, std::vector<std::u16string> items, std::optional<size_t> selected,
                    PopupValue::Chosen chosen) {
    return row->AddChildView(std::make_unique<PopupValue>(name, std::move(items), selected, std::move(chosen)));
  }
  // The row the control `inside` is in gets a chip before its title.
  void AddRowChip(views::View* inside, const gfx::VectorIcon& icon, SkColor color) {
    if (auto* row = views::AsViewClass<SettingsRow>(inside->parent())) row->AddChip(MakeChip(icon, color));
  }
  views::ToggleButton* Bool(views::View* card, const std::u16string& text, PrefService* prefs,
            const char* key, bool resettable = false) {
    auto* row = Row(card, text);
    const auto* pref = prefs ? prefs->FindPreference(key) : nullptr;
    if (resettable) AddReset(row, text, key);
    auto* toggle = row->AddChildView(std::make_unique<SettingsSwitch>());
    StyleToggle(toggle);
    toggle->GetViewAccessibility().SetName(text);
    toggle->SetIsOn(pref && pref->GetValue()->is_bool() && prefs->GetBoolean(key));
    if (std::string_view(key) == kAutomaticPiP) toggle->SetIsOn(AutomaticPiPEnabled(prefs));
    if (std::string_view(key) == kSharedQuotes) toggle->SetIsOn(SharedQuotesEnabled(prefs));
    if (std::string_view(key) == kSoundEffects || std::string_view(key) == kReorderHaptics ||
        std::string_view(key) == kFolderPreviews ||
        std::string_view(key) == kSidebarEdgeReveal) toggle->SetIsOn(LocalFeatureEnabled(prefs, key));
    toggle->SetEnabled(pref && pref->IsUserModifiable() && pref->GetValue()->is_bool());
    const FileSettings::RowState file_row = FileSettings::Get().Row(key, prefs);
    if (file_row.file_controlled) toggle->SetEnabled(file_row.writable && pref && pref->GetValue()->is_bool());
    toggle->SetCallback(base::BindRepeating(
        [](base::WeakPtr<SettingsView> view, views::ToggleButton* button, const char* name) {
          if (!view || !view->browser_) return;
          // Covered by settings.toml: the file's line when it sets the key, else the own value (the Profile's, or the browser's for a browser-wide setting).
          if (config::FindSettingByPref(name)) {
            view->ChangeSetting(view->PrefsFor(name), name, config::PrefValue::Bool(button->GetIsOn()));
            return;
          }
          auto* prefs = view->ProfilePrefs();
#if BUILDFLAG(IS_MAC)
          if (std::string_view(name) == prefs::kConfirmToQuitEnabled)
            prefs = g_browser_process->local_state();
#endif
          // The browser's own, never a file.
          if (std::string_view(name) == kProgramsAllowedPref || std::string_view(name) == kSyncCustomizationsPref) prefs = g_browser_process->local_state();
          const auto* pref = prefs ? prefs->FindPreference(name) : nullptr;
          if (pref && pref->IsUserModifiable() && pref->GetValue()->is_bool())
            prefs->SetBoolean(name, button->GetIsOn());
        }, weak_.GetWeakPtr(), base::Unretained(toggle), key));
    AddFileNote(card, key);
    return toggle;
  }
  views::LabelButton* Action(views::View* card, const std::u16string& text,
                             const std::u16string& button_text, base::RepeatingClosure action, const std::u16string& accessible_name = std::u16string()) {
    auto* row = Row(card, text);
    auto* button = row->AddChildView(std::make_unique<views::LabelButton>(std::move(action), button_text));
    StyleButton(button);
    button->GetViewAccessibility().SetName(accessible_name.empty() ? button_text : accessible_name);
    return button;
  }
  base::RepeatingClosure Page(std::string page) {
    return base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser, std::string path) {
      if (browser) chrome::ShowSettingsSubPage(browser.get(), path);
    }, browser_, std::move(page));
  }
  // "2 Spaces" for a Profile of the list, or nothing while it is read (a Profile that is not loaded has its Spaces read from its file, off the UI thread).
  std::u16string SpaceCountText(ProfileManager* manager, const base::FilePath& path) {
    auto text = [](size_t count) { return SpaceCountLabel(count); };
    if (auto* profile = manager->GetProfileByPath(path); profile && profile_observations_.IsObservingSource(profile)) {
      if (const auto count = SettingsSpaceCount(profile->GetPrefs())) return text(*count);
    } else if (const auto it = saved_space_counts_.find(path); it != saved_space_counts_.end()) {
      if (it->second) return text(*it->second);
    } else if (pending_space_counts_.insert(path).second) {
      base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&ReadProfileSpaceCount, path),
          base::BindOnce([](base::WeakPtr<SettingsView> view, base::FilePath path, std::optional<size_t> count) {
            if (!view) return;
            view->pending_space_counts_.erase(path);
            auto* manager = g_browser_process->profile_manager();
            if (!manager || !manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path)) return;
            // A Profile may have loaded while the disk read was running.
            if (!manager->GetProfileByPath(path)) view->saved_space_counts_[path] = count;
            view->QueueProfilesRefresh();
          }, weak_.GetWeakPtr(), path));
    }
    return std::u16string();
  }
  // Settings > Profiles: a group with a row for each Profile (a dot, its name, how many Spaces, and "›"); a row opens that Profile's own settings. Then making one, and bringing
  // one in from another browser.
  void ProfilesPage() {
    auto* manager = g_browser_process->profile_manager();
    if (!manager) return;
    Label(body_, u"Profiles keep history, logins, cookies and extensions separate. Spaces organize tabs within a Profile.", true);
    Header(u"Profiles");
    auto* list = Card();
    for (auto* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
      // One an import hasn't published yet (or that is being removed) isn't a Profile to open.
      if (entry->IsOmitted()) continue;
      const auto path = entry->GetPath();
      auto label = entry->GetLocalProfileName();
      if (label.empty()) label = u"Profile";
      const bool selected = path == browser_->GetProfile()->GetPath();
      auto* row = list->AddChildView(std::make_unique<SettingsNavRow>(
          base::BindRepeating(&SettingsView::OpenProfile, weak_.GetWeakPtr(), path), label, u"Select Profile: " + label, true));
      auto dot = std::make_unique<views::View>();
      dot->SetPreferredSize(gfx::Size(12, 12));
      dot->SetBackground(views::CreateRoundedRectBackground(selected ? kAccent : SkColorSetRGB(88, 87, 87), 6));
      row->AddLeading(std::move(dot));
      if (selected) row->SetTooltipText(u"Current Profile");
      if (const std::u16string count = SpaceCountText(manager, path); !count.empty()) row->SetTrailingText(count);
    }
    ButtonsBelow({{u"Create Profile…", u"Add Profile…", Command(IDC_ADD_NEW_PROFILE)},
                  {u"Manage Profiles…", u"Manage Profiles…", Command(IDC_MANAGE_CHROME_PROFILES)}});
    if (base::FeatureList::IsEnabled(kBrowserImportPreview)) {
      Header(u"Import");
      auto* organization = Card();
      Action(organization, u"Bring Profiles, folders and saved pages", u"Import from Browser…", base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
        if (browser) ShowBrowserImport(browser.get());
      }, browser_));
      Action(organization, u"Installed extensions from your source Profile", u"Restore imported extensions…", base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
        if (browser) ShowImportedExtensions(browser.get());
      }, browser_));
    }
  }
  // A row of the list was pressed: this window's own Profile has its page here; another Profile's page is that Profile's Settings window (it reads only its own preferences).
  void OpenProfile(base::FilePath path) {
    if (!browser_) return;
    if (path == browser_->GetProfile()->GetPath()) QueueGoSub(kPageProfiles, 1);
    else SwitchProfile(path);
  }
  // The page of this window's Profile: its theme, search, downloads and documents, extensions, and what to do with the Profile itself.
  void ProfilePage() {
    auto* prefs = ProfilePrefs();
    ProfileThemeSection::Actions theme_actions;
    theme_actions.choose_mode = base::BindRepeating(&SettingsView::ChooseMode, weak_.GetWeakPtr());
    theme_actions.add_mode_note = base::BindRepeating([](base::WeakPtr<SettingsView> view, views::View* card) {
      if (view) view->AddFileNote(card, kAppearanceModePref);
    }, weak_.GetWeakPtr());
    theme_actions.resized = base::BindRepeating(&SettingsView::PageResized, weak_.GetWeakPtr());
    theme_actions.colours_closed = base::BindRepeating(&SettingsView::ThemeColoursClosed, weak_.GetWeakPtr());
    theme_actions.theme_saved = base::BindRepeating(&SettingsView::ThemeSaved, weak_.GetWeakPtr());
    theme_actions.save_dialog_closed = base::BindRepeating(&SettingsView::ThemeSaveDialogClosed, weak_.GetWeakPtr());
    theme_section_ = body_->AddChildView(std::make_unique<ProfileThemeSection>(browser_, &picked_colours_, std::move(theme_actions)));
    Header(u"Search");
    auto* card = Card();
    SearchEngine(card);
    Action(card, u"Search engines and site search", u"Search Settings…", Page("searchEngines"));
    Bool(card, u"Include search engine suggestions", prefs, prefs::kSearchSuggestEnabled);
    // Command bar keyword search (crescent/command_bar_scope.h).
    Bool(card, u"Show Google's Web results, without AI Overviews", prefs, kHideAiOverviewsPref);
    Bool(card, u"Also hide AI answers on DuckDuckGo and Brave Search", prefs, kHideAiOtherEnginesPref);
    Label(card, u"DuckDuckGo opens its no-AI site, which is another address: a network that enforces SafeSearch for "
                u"duckduckgo.com itself doesn't cover it. Brave Search is asked not to answer with AI. Bing offers no "
                u"switch in its address.", true);
    Bool(card, u"Ask search engines to filter explicit results", prefs, kSafeSearchPref);
    Label(card, u"Adds SafeSearch to Google, Bing and DuckDuckGo searches started from the command bar. Other engines are left as they are.", true);
    PrivateSearchEngine(card);
    Label(body_, u"Applies to searches started from the command bar. Type a search engine's keyword and press Tab to "
                 u"search only it; @tabs, @history, @bookmarks, @spaces and @actions search only those.", true);
    Header(u"Downloads and documents");
    auto* files = Card();
    DownloadLocation(files);
    NewDocumentControls(files);
    Header(u"Extensions");
    Action(Card(), u"Manage extensions in this Profile", u"Extensions…", Command(IDC_MANAGE_EXTENSIONS));
    Header(u"This Profile");
    auto* actions = Card();
    Action(actions, u"Change this Profile’s name", u"Rename Profile…", base::BindRepeating(&SettingsView::RenameProfile, weak_.GetWeakPtr()));
    Action(actions, u"Pick the picture or colour that stands for it", u"Choose Profile Icon…",
           base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> w) { if (w) ShowProfileIconPicker(w.get()); }, browser_));
    auto* manager = g_browser_process->profile_manager();
    auto* remove = Action(actions, u"Delete this Profile and its data", u"Remove Profile…", base::BindRepeating(&SettingsView::RemoveProfile, weak_.GetWeakPtr()));
    remove->SetEnabled(manager && profiles::IsMultipleProfilesEnabled() && manager->GetNumberOfProfiles() > 1);
  }
  void RemoveProfile() {
    auto* manager = g_browser_process->profile_manager();
    if (!browser_ || !GetWidget() || !manager || manager->GetNumberOfProfiles() <= 1 || !profiles::IsMultipleProfilesEnabled()) return;
    // One dialog for deleting a Profile, from here, from the undo of an import and from Chromium's own Profile picker (crescent/profile_delete_view.cc): the typed name, what goes with it and
    // what happens to its Spaces. Remove works on this window's own Profile.
    ShowDeleteProfileDialog(GetWidget()->GetNativeWindow(), browser_->GetProfile()->GetPath());
  }
  void SwitchProfile(base::FilePath path) {
    if (!browser_ || switching_profile_ || path == browser_->GetProfile()->GetPath()) return;
    switching_profile_ = true;
    profiles::SwitchToProfile(path, false, base::BindOnce(
        [](base::WeakPtr<SettingsView> view, BrowserWindowInterface* target) {
          if (!view || !view->browser_) return;
          view->switching_profile_ = false;
          if (!target) {
            view->Label(view->body_, u"This Profile could not be opened. Please try again.", true);
            view->InvalidateLayout();
            return;
          }
          // The destination view reads only its own Profile's PrefService.
          ShowCrescentSettingsAt(target, kPageProfiles, 1, /*navigate=*/true);
          if (view->GetWidget()) view->GetWidget()->Close();
        }, weak_.GetWeakPtr()));
  }
  void ChooseIcon(int style) {
#if BUILDFLAG(IS_MAC)
    if (!browser_ || !IsAppIconStyle(style)) return;
    auto* prefs = g_browser_process->local_state();
    const auto* pref = prefs->FindPreference(kAppIconStyle);
    if (!pref || !pref->IsUserModifiable()) return;
    prefs->SetInteger(kAppIconStyle, style);
    UpdateDockIcon(browser_->GetProfile());
    QueueSelect(kPageAppearance);
#endif
  }
  void PageResized() {
    InvalidateLayout();
    if (GetWidget()) GetWidget()->LayoutRootViewIfNecessary();
  }
  // The Profile's theme changed: the section on its page draws itself again, in place. Appearance shows its name, and the app icon follows its colour mode.
  void ThemeChanged() {
    if (browser_) picked_colours_.Note(ReadThemeSettings(ProfilePrefs()));
    if (theme_section_) theme_section_->QueueRebuild();
    else QueueProfilesRefresh();
  }
  // Where keyboard focus goes as the colours on the Profile's page close: back to what opened them; after Save as Theme, to the new theme's card.
  void ThemeColoursClosed(ThemeFocusTarget opener, bool saving) {
    if (saving) return;  // the dialog is next
    QueueThemeFocus(FocusAfterColours(opener), /*unless_elsewhere=*/true);
  }
  void ThemeSaved() { theme_saved_ = true; }
  void ThemeSaveDialogClosed(ThemeFocusTarget opener) {
    QueueThemeFocus(std::exchange(theme_saved_, false) ? std::vector<ThemeFocusTarget>{ThemeFocusTarget::kSelectedCard}
                                                       : FocusAfterColours(opener),
                    /*unless_elsewhere=*/false);
  }
  // Once the section has caught up with the Profile.
  void QueueThemeFocus(std::vector<ThemeFocusTarget> targets, bool unless_elsewhere) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
        [](base::WeakPtr<SettingsView> view, std::vector<ThemeFocusTarget> targets, bool unless_elsewhere) {
          if (view && view->theme_section_) view->theme_section_->FocusOn(targets, unless_elsewhere);
        }, weak_.GetWeakPtr(), std::move(targets), unless_elsewhere));
  }
  void ChooseMode(AppearanceMode mode) {
    // Set in settings.toml: the choice changes that one line of the file. The dock icon and this page follow the reload, like every other window.
    if (browser_ && FileSettings::Get().Row(kAppearanceModePref, ProfilePrefs()).file_controlled) {
      ChangeSetting(ProfilePrefs(), kAppearanceModePref, config::PrefValue::String(AppearanceModeName(mode)));
      return;
    }
    if (!browser_ || !WriteAppearanceMode(ProfilePrefs(), mode)) return;
#if BUILDFLAG(IS_MAC)
    UpdateDockIcon(browser_->GetProfile());
#endif
  }
  void Icons() {
    // The theme is a Profile's setting: it is chosen on the Profile's own page.
    auto* theme_row = Row(Card(), u"Theme");
    const std::u16string theme_name = ThemeName(ReadTheme(ProfilePrefs()));
    auto* shown_name = Label(theme_row, theme_name);
    shown_name->SetEnabledColor(kMuted);
    shown_name->SetMultiLine(false);
    auto* change = theme_row->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SettingsView::QueueGoSub, weak_.GetWeakPtr(), static_cast<size_t>(kPageProfiles), static_cast<size_t>(1)),
        u"Change…"));
    StyleButton(change);
    change->GetViewAccessibility().SetName(u"Change…");
    change->GetViewAccessibility().SetDescription(u"Choose the theme of this Profile: " + theme_name);
    ThemedFilesCard();
    // How the page sits in the window, and its default zoom
    // (crescent/page_frame.h).
    Label(body_, u"Page", false);
    auto* page = Card();
    Choice(page, u"Page frame", kPageFramePref, {u"Rounded card", u"Square card", u"Edge to edge"},
           {static_cast<int>(PageFrame::kCard), static_cast<int>(PageFrame::kSquare),
            static_cast<int>(PageFrame::kEdge)}, /*resettable=*/true);
    Label(page, u"Edge to edge leaves no margin around the page. Drag the window from the sidebar or the bar above a page.",
          true);
    PageZoomChoice(page);
    // The sidebar's Favorites and unloaded tabs (crescent/tab_appearance.h).
    Label(body_, u"Sidebar", false);
    auto* sidebar = Card();
    // How it all looks now, drawn from the settings below.
    {
      auto read = [this](const char* key, int fallback) {
        const auto* pref = ProfilePrefs() ? ProfilePrefs()->FindPreference(key) : nullptr;
        return pref && pref->GetValue()->is_int() ? pref->GetValue()->GetInt() : fallback;
      };
      AppearancePreview::Choices shown;
      shown.frame = read(kPageFramePref, static_cast<int>(PageFrame::kCard));
      shown.scale = read(kTabScalePref, kDefaultTabScale);
      shown.spacing = read(kTabSpacingPref, kDefaultTabSpacing);
      shown.favorites = read(kFavoriteColumnsPref, kDefaultFavoriteColumns);
      // A right-to-left window keeps its sidebar on the right whatever the setting says.
      shown.on_right = SidebarOnRight(read(kSidebarSidePref, kDefaultSidebarSide)) || base::i18n::IsRTL();
      const auto* dim = ProfilePrefs() ? ProfilePrefs()->FindPreference(kDimUnloadedPref) : nullptr;
      shown.dim_unloaded = dim && dim->GetValue()->is_bool() && dim->GetValue()->GetBool();
      auto* holder = sidebar->AddChildView(std::make_unique<views::View>());
      holder->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                                  gfx::Insets::VH(10, 0)))
          ->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
      holder->AddChildView(std::make_unique<AppearancePreview>(shown));
    }
    if (base::i18n::IsRTL()) {
      Label(sidebar, u"In a right-to-left language the sidebar stays on the right edge.", true);
    } else {
      Choice(sidebar, u"Sidebar on", kSidebarSidePref, {u"Left", u"Right"}, {0, 1}, /*resettable=*/true);
    }
    Choice(sidebar, u"Tab size", kTabScalePref, {u"Compact", u"Default", u"Large"}, {0, 1, 2}, /*resettable=*/true);
    Choice(sidebar, u"Tab spacing", kTabSpacingPref, {u"Tight", u"Default", u"Roomy"}, {0, 1, 2}, /*resettable=*/true);
    Choice(sidebar, u"Favorites per row", kFavoriteColumnsPref, {u"3", u"4"},
           {kFavoriteColumnChoices[0], kFavoriteColumnChoices[1]},
           /*resettable=*/true);
    Bool(sidebar, u"Dim tabs that aren’t loaded", ProfilePrefs(), kDimUnloadedPref, /*resettable=*/true);
    Label(sidebar, u"A pinned page that hasn’t been opened this session, and a tab put to sleep, are drawn dimmer until you open them.", true);
#if !BUILDFLAG(IS_WIN)  // Windows has no icon choice: the whole part is left out there
    auto* prefs = g_browser_process->local_state();
    const auto* pref = prefs->FindPreference(kAppIconStyle);
    bool supported = pref && pref->IsUserModifiable();
#if !BUILDFLAG(IS_MAC)
    supported = false;
#endif
    int selected = prefs->GetInteger(kAppIconStyle);
    if (!IsAppIconStyle(selected)) selected = kAppIconMatchMode;
    const AppearanceMode mode = ReadAppearanceMode(ProfilePrefs());
    Label(body_, u"With Match Colour Mode, the Dock icon follows the Profile you are using.", true);
    Label(body_, u"Choose your Crescent icon", false);
    auto* card = Card();
    {
      auto* row = Row(card, std::u16string(kAppIconMatchName));
      auto* icon = row->AddChildView(std::make_unique<views::ImageView>());
      icon->SetImage(ui::ImageModel::FromImageSkia(BuildAppIcon(kAppIconMatchMode, 42, mode)));
      auto* radio = row->AddChildView(std::make_unique<views::RadioButton>(u"Use " + std::u16string(kAppIconMatchName), 1));
      radio->SetChecked(selected == kAppIconMatchMode);
      radio->SetEnabled(supported);
      radio->SetCallback(base::BindRepeating(&SettingsView::ChooseIcon, weak_.GetWeakPtr(), kAppIconMatchMode));
    }
    // Every icon of the shared set, in catalogue order, as rows of tiles.
    constexpr size_t kTilesPerRow = 5;
    auto* grid = card->AddChildView(std::make_unique<views::View>());
    grid->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(8, 10), 6));
    views::View* tiles = nullptr;
    for (size_t i = 0; i < kAppIcons.size(); ++i) {
      const AppIconEntry& icon = kAppIcons[i];
      if (i % kTilesPerRow == 0) {
        tiles = grid->AddChildView(std::make_unique<views::View>());
        tiles->SetLayoutManager(std::make_unique<views::BoxLayout>(
            views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
      }
      auto* tile = tiles->AddChildView(std::make_unique<AppIconTile>(
          base::BindRepeating(&SettingsView::ChooseIcon, weak_.GetWeakPtr(), icon.code),
          icon.name, icon.meaning, BuildAppIcon(icon.code, AppIconTile::kPicture), icon.code == selected));
      tile->SetEnabled(supported);
    }
    // What the icon in use stands for. Match Colour Mode follows the Profile, so it shows that icon's.
    if (const AppIconEntry* chosen = FindAppIcon(ResolveAppIconCode(selected, mode))) {
      Label(card, std::u16string(chosen->name) + u": " + std::u16string(chosen->meaning), true);
    }
#if !BUILDFLAG(IS_MAC)
    Label(body_, u"Icon changes are available on macOS.", true);
#endif
#endif
    Action(Card(), u"Look, import, privacy and shortcuts", u"Welcome to Crescent Browser…",
           base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
             if (browser) ShowCrescentWelcome(browser.get());
           }, browser_));
    Action(Card(), u"Tabs and folders, the command bar, Split View", u"Getting Started…",
           base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
             if (browser) ShowCrescentGuide(browser.get());
           }, browser_));
  }
  // The Profile's default page zoom, as Chromium keeps it (a zoom level in
  // the Profile's zoom prefs); a page's own zoom still overrides it. A
  // default set elsewhere (chrome://settings) is listed as it is.
  void PageZoomChoice(views::View* card) {
    auto* zoom = browser_ ? browser_->GetProfile()->GetOriginalProfile()->GetZoomLevelPrefs() : nullptr;
    const double current = zoom ? blink::ZoomLevelToZoomFactor(zoom->GetDefaultZoomLevelPref()) : 1.0;
    std::vector<double> factors = PageZoomChoices(current);
    std::vector<std::u16string> items;
    for (size_t i = 0; i < factors.size(); ++i) {
      const int tenths = PageZoomTenths(factors[i]);
      items.emplace_back(PageZoomNeedsTenths(factors, i)
                             ? base::NumberToString16(tenths / 10) + u"." + base::NumberToString16(tenths % 10) + u"%"
                             : base::NumberToString16(PageZoomPercent(factors[i])) + u"%");
    }
    const std::u16string text = u"Default page zoom";
    auto* box = Popup(Row(card, text), text, std::move(items), PageZoomIndex(factors, current),
        base::BindRepeating(
            [](base::WeakPtr<SettingsView> view, std::vector<double> factors, size_t index) {
              if (!view || !view->browser_) return;
              auto* prefs = view->browser_->GetProfile()->GetOriginalProfile()->GetZoomLevelPrefs();
              if (!prefs || index >= factors.size()) return;
              if (SamePageZoom(blink::ZoomLevelToZoomFactor(prefs->GetDefaultZoomLevelPref()), factors[index])) return;
              prefs->SetDefaultZoomLevelPref(blink::ZoomFactorToZoomLevel(factors[index]));
            }, weak_.GetWeakPtr(), factors));
    box->SetEnabledLook(zoom != nullptr);
  }
  // A small "Reset" at the end of a row whose setting isn't its default
  // (Settings › Appearance): it puts the setting back, and the page redraws.
  void AddReset(views::View* row, const std::u16string& text, const char* key) {
    PrefService* prefs = ProfilePrefs();
    const auto* pref = prefs ? prefs->FindPreference(key) : nullptr;
    // A value saved as the default (the Profile file names it) is the default.
    const base::Value* default_value = prefs ? prefs->GetDefaultPrefValue(key) : nullptr;
    if (!pref || pref->IsDefaultValue() || (default_value && *default_value == *pref->GetValue()) ||
        !pref->IsUserModifiable())
      return;
    auto* button = row->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(
            [](base::WeakPtr<SettingsView> view, const char* name) {
              if (!view || !view->ProfilePrefs()) return;
              // The button was drawn before settings.toml may have started to set the key: then it is the file's value for every Profile, and this would only
              // clear the Profile's own, out of sight. The page is drawn again from the file's change.
              const auto* current = view->ProfilePrefs()->FindPreference(name);
              if (!current || !current->IsUserModifiable() || FileSettings::Get().Row(name).in_file) return;
              view->ProfilePrefs()->ClearPref(name);
            },
            weak_.GetWeakPtr(), key),
        u"Reset"));
    StyleButton(button);
    button->GetViewAccessibility().SetName(u"Reset " + text);
    button->SetTooltipText(u"Back to the default");
  }
  void Choice(views::View* card, const std::u16string& text, const char* key,
              const std::vector<std::u16string>& labels, const std::vector<int>& values, bool resettable = false) {
    auto* row = Row(card, text);
    auto* prefs = ProfilePrefs();
    const auto* pref = prefs ? prefs->FindPreference(key) : nullptr;
    bool enabled = pref && pref->IsUserModifiable() && pref->GetValue()->is_int();
    // A key set in settings.toml is the file's value for every Profile: the control then changes that one line of the file (see FileSettings).
    const FileSettings::RowState file_row = FileSettings::Get().Row(key, prefs);
    if (file_row.file_controlled) enabled = file_row.writable && pref && pref->GetValue()->is_int();
    std::optional<int> current;
    if (pref && pref->GetValue()->is_int()) current = prefs->GetInteger(key);
    if (std::string_view(key) == kAutoArchiveHours)
      current = EffectiveAutoArchiveHours(prefs);
    // A stored 5 or 6 (from before the cap of four) is shown, and laid out, as 4.
    if (current && std::string_view(key) == kFavoriteColumnsPref)
      current = ParseFavoriteColumns(*current);
    std::optional<size_t> selected;
    if (current) {
      auto it = std::ranges::find(values, *current);
      if (it != values.end()) selected = static_cast<size_t>(it - values.begin());
    }
    auto* box = Popup(row, text, labels, selected, base::BindRepeating(
        [](base::WeakPtr<SettingsView> view, const char* key, std::vector<int> values, size_t index) {
          if (!view || !view->browser_) return;
          auto* prefs = view->ProfilePrefs();
          const auto* pref = prefs->FindPreference(key);
          if (index >= values.size()) return;
          if (config::FindSettingByPref(key)) {  // covered by settings.toml: the file's line when it sets the key, else the Profile's own value
            view->ChangeSetting(prefs, key, config::PrefValue::Integer(values[index]));
            return;
          }
          if (pref && pref->IsUserModifiable())
            prefs->SetInteger(key, values[index]);
        }, weak_.GetWeakPtr(), key, values));
    box->SetEnabledLook(enabled);
    if (resettable) AddReset(row, text, key);
    AddFileNote(card, key);
  }
  // Under the control of a setting that settings.toml sets: whose value it is, or why Crescent can't change it, or why the last change failed.
  void AddFileNote(views::View* card, const char* key) {
    const FileSettings::RowState file_row = FileSettings::Get().Row(key, PrefsFor(key));
    if (!file_row.file_controlled) {
      file_write_failures_.erase(key);
      return;
    }
    auto failure = file_write_failures_.find(key);
    if (failure != file_write_failures_.end()) Label(card, failure->second, true);
    else if (!file_row.note.empty()) Label(card, file_row.note, true);
    // The engine settings.toml names is not one of this Profile's.
    if (std::string_view(key) == kPrivateEnginePref && !unknown_private_engine_.empty()) Label(card, unknown_private_engine_, true);
  }
  // Changes a covered setting: one line of the user's settings.toml when the file sets it (or the setting is browser-wide), the Profile's own value when not. The control is not changed here:
  // a file's reload tells every window (and this one) the new value, and the page is drawn again from that. A failure is shown under the control (the page is
  // drawn again, so the control shows the value that still holds).
  void ChangeSetting(PrefService* prefs, const char* key, config::PrefValue value) {
    file_write_failures_.erase(key);
    FileSettings::Get().Change(prefs, key, std::move(value), base::BindOnce(
        [](base::WeakPtr<SettingsView> view, std::string key, std::u16string error) {
          // Only a refused write of the file is shown (a Profile's own value that cannot be changed is disabled in its row, as it always was).
          if (!view || error.empty() || !FileSettings::Get().Row(key, view->PrefsFor(key.c_str())).file_controlled) return;
          view->file_write_failures_[key] = u"Couldn't change settings.toml: " + error;
          view->QueueFileSettingsRefresh();  // the failed row may be on Privacy
        }, weak_.GetWeakPtr(), std::string(key)));
  }
  void RestoreSessionControl(views::View* card) {
    auto* row = Row(card, u"Restore windows from previous session");
    auto* toggle = row->AddChildView(std::make_unique<SettingsSwitch>());
    StyleToggle(toggle);
    toggle->GetViewAccessibility().SetName(u"Restore windows from previous session");
    const auto* pref = ProfilePrefs()->FindPreference(prefs::kRestoreOnStartup);
    const int mode = ProfilePrefs()->GetInteger(prefs::kRestoreOnStartup);
    toggle->SetIsOn(mode == SessionStartupPref::kPrefValueLast || mode == SessionStartupPref::kPrefValueLastAndURLs);
    toggle->SetEnabled(pref && pref->IsUserModifiable());
    toggle->SetCallback(base::BindRepeating([](base::WeakPtr<SettingsView> view, views::ToggleButton* toggle) {
      if (!view || !view->browser_) return;
      auto* prefs = view->ProfilePrefs();
      if (!WritableSetting(prefs, prefs::kRestoreOnStartup, base::Value::Type::INTEGER)) return;
      const int current = prefs->GetInteger(prefs::kRestoreOnStartup);
      const bool pages = current == SessionStartupPref::kPrefValueURLs || current == SessionStartupPref::kPrefValueLastAndURLs;
      prefs->SetInteger(prefs::kRestoreOnStartup, toggle->GetIsOn()
          ? (pages ? SessionStartupPref::kPrefValueLastAndURLs : SessionStartupPref::kPrefValueLast)
          : (pages ? SessionStartupPref::kPrefValueURLs : SessionStartupPref::kPrefValueNewTab));
    }, weak_.GetWeakPtr(), base::Unretained(toggle)));
  }
  void ShortcutQueryChanged() {
    if (!shortcut_search_) return;
    shortcut_query_ = shortcut_search_->GetText();
    RenderShortcutRows();
  }
  // The command's first key: the one its menu shows.
  bool ShortcutBinding(int command, ui::Accelerator* accelerator) const {
    const auto keys = ShortcutKeysOf(ConfigService::Get(), g_browser_process->local_state(), command);
    if (keys.empty()) return false;
    *accelerator = keys.front().key;
    return true;
  }
  void RenderShortcutRows() {
    if (!shortcut_rows_ || !browser_) return;
    shortcut_rows_->RemoveAllChildViews();
    size_t shown = 0;
    for (const auto& entry : kSettingsShortcutCommands) {
      // menus.toml can give a command a new name ("Done · Archive Tab": the old name stays so the command is still known) or take it out of the command bar. Its keys are
      // the same either way.
      const config::MenuNode* over = MenuFileEntries::Get().OverrideOf(entry.name);
      const std::u16string label = MenuSettingsLabel(over, entry.label);
      // Every key the command has now, each with where it comes from. A search looks at one key at a time.
      std::u16string text;
      bool matches = ShortcutSearchMatches(shortcut_query_, label, std::u16string_view());
      for (const auto& key : ShortcutKeysOf(ConfigService::Get(), g_browser_process->local_state(), entry.id)) {
        const std::u16string name = key.key.GetShortcutText();
        matches |= ShortcutSearchMatches(shortcut_query_, label, name);
        text += (text.empty() ? u"" : u",  ") + name + u" · " + std::u16string(ShortcutKeySourceName(key.source));
      }
      // Its sequences, held modifiers, mouse buttons and swipes: lines of the file only, which Settings shows and never changes.
      for (const std::u16string& name : ShortcutTriggersOf(ConfigService::Get(), entry.id)) {
        matches |= ShortcutSearchMatches(shortcut_query_, label, name);
        text += (text.empty() ? u"" : u",  ") + name + u" · File";
      }
      if (!matches) continue;
      // A row is the button that edits it: the command at the start (and its new name from menus.toml), its keys at the end, after the mark when the menus take the
      // command out of the command bar. What the row says is crescent/menu_bar.h's MenuShortcutRow.
      const MenuShortcutRowText text_of_row = MenuShortcutRow(over, entry.label, text);
      auto* row = shortcut_rows_->AddChildView(std::make_unique<SettingsNavRow>(
          base::BindRepeating(&SettingsView::EditShortcut, weak_.GetWeakPtr(), entry.id, std::u16string(entry.label)),
          text_of_row.label, u"Edit shortcut: " + text_of_row.label, /*chevron=*/false, /*height=*/36));
      row->SetTrailingText(text_of_row.trailing);
      ++shown;
    }
    if (!shown) Row(shortcut_rows_, u"No matching commands.")->title()->SetEnabledColor(kMuted);
    shortcut_count_->SetText(base::NumberToString16(shown) + (shown == 1 ? u" command shown" : u" commands shown"));
    InvalidateLayout();
  }
  // The two tabs at the top of the Shortcuts page. The second is the page below the first, so Back returns from it.
  void ShortcutTabs() {
    auto* tabs = body_->AddChildView(std::make_unique<views::View>());
    tabs->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(0, 10, 4, 10), 8));
    tabs->GetViewAccessibility().SetRole(ax::mojom::Role::kTabList);
    tabs->GetViewAccessibility().SetName(u"Shortcuts");
    for (size_t i = 0; i < kShortcutTabs.size(); ++i) {
      const std::u16string name(kShortcutTabs[i]);
      auto* tab = tabs->AddChildView(std::make_unique<views::LabelButton>(
          base::BindRepeating(&SettingsView::QueueGoSub, weak_.GetWeakPtr(), static_cast<size_t>(kPageShortcuts), i), name));
      if (i == sub_) {
        StyleAccentButton(tab);
      } else {
        StyleButton(tab);
      }
      tab->GetViewAccessibility().SetRole(ax::mojom::Role::kTab);
      tab->GetViewAccessibility().SetName(name);
      tab->GetViewAccessibility().SetIsSelected(i == sub_);
    }
    shortcut_tabs_ = tabs;
  }
  // keybindings.toml as it is, with what each line does. It only reads: the editor and the other tab change the file.
  void KeybindingsFile() {
    ShortcutTabs();
    Gap(14);
    KeybindingsFilePane::Actions actions;
    actions.only_changes = base::BindRepeating([](base::WeakPtr<SettingsView> view, bool on) {
      if (!view) return;
      view->only_key_changes_ = on;
      view->UpdateKeybindingsFile();
    }, weak_.GetWeakPtr());
    actions.open_file = base::BindRepeating(&SettingsView::OpenKeybindingsFile, weak_.GetWeakPtr());
    actions.show_file = base::BindRepeating(&SettingsView::ShowKeybindingsFile, weak_.GetWeakPtr());
    actions.open_folder = base::BindRepeating(&SettingsView::OpenConfigFolder, weak_.GetWeakPtr());
    // The text is made only while a tab is open, and nobody else hears of it.
    if (auto* service = ConfigService::Get()) {
      keys_text_subscription_ = service->SubscribeToKeybindingsText(base::BindRepeating(&SettingsView::UpdateKeybindingsFile, weak_.GetWeakPtr()));
    }
    keys_pane_ = body_->AddChildView(std::make_unique<KeybindingsFilePane>(actions, only_key_changes_));
    UpdateKeybindingsFile();
  }
  // The tab as the file is now, changed where it is.
  void UpdateKeybindingsFile() {
    if (!keys_pane_) return;
    const ConfigService* service = ConfigService::Get();
    const base::Time read = service ? service->keybindings_read_time() : base::Time();
    keys_pane_->Show(KeybindingsPageNow(service, only_key_changes_, read.is_null() ? std::string() : base::UTF16ToUTF8(base::TimeFormatTimeOfDay(read))));
  }
  static base::FilePath KeybindingsPath() {
    const ConfigService* service = ConfigService::Get();
    return service && !service->config_folder().empty() ? service->config_folder().AppendASCII(config::kKeybindingsFileName) : base::FilePath();
  }
  // The file may be a link to anything, and opening a program starts it: what it is is looked at first, off this thread.
  void OpenKeybindingsFile() {
    const base::FilePath file = KeybindingsPath();
    if (file.empty()) return;
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
                                                 base::BindOnce(&LookAtCommandPath, file, base::FilePath(), std::string()),
                                                 base::BindOnce(&SettingsView::OpenKnownKeybindingsFile, weak_.GetWeakPtr()));
  }
  void OpenKnownKeybindingsFile(CommandPathFacts facts) {
    if (!browser_) return;
    const std::u16string refusal = KeybindingsOpenRefusal(facts);
    if (keys_pane_) keys_pane_->Say(refusal);
    if (!refusal.empty()) return;
    platform_util::OpenItem(browser_->GetProfile(), facts.real, platform_util::OPEN_FILE, base::BindOnce(
        [](base::WeakPtr<SettingsView> view, platform_util::OpenOperationResult result) {
          if (view && view->keys_pane_ && result != platform_util::OPEN_SUCCEEDED) view->keys_pane_->Say(u"The system could not open keybindings.toml.");
        }, weak_.GetWeakPtr()));
  }
  void ShowKeybindingsFile() {
    const base::FilePath file = KeybindingsPath();
    if (browser_ && !file.empty()) platform_util::ShowItemInFolder(browser_->GetProfile(), file);
  }
  void Shortcuts() {
    ShortcutTabs();
    Label(body_, u"Perform common actions faster. Select a command to change its keyboard shortcut. Custom shortcuts apply to browser windows in every Profile on this computer.", true);
    shortcut_state_ = ShortcutPageState();
    shortcut_menus_ = MenuFileEntries::Get().resolved();
    if (!shortcut_state_.first.empty()) Label(body_, base::UTF8ToUTF16(shortcut_state_.first), true);
    // A line of the file that does nothing (a key the system keeps, an unknown command).
    if (const std::u16string warning = ShortcutFileWarning(ConfigService::Get()); !warning.empty()) Label(body_, warning, true);
    auto* search = body_->AddChildView(std::make_unique<views::Textfield>());
    search->SetBackgroundColor(kCard);
    shortcut_search_ = search;
    search->SetPlaceholderText(u"Search commands or shortcuts");
    search->GetViewAccessibility().SetName(u"Search commands or shortcuts");
    search->SetText(shortcut_query_);
    shortcut_count_ = Label(body_, u"", true);
    auto* tools = Card();
    Action(tools, u"Start with the basics", u"Learn Essential Shortcuts",
        base::BindRepeating(&SettingsView::EssentialShortcuts, weak_.GetWeakPtr()));
    Action(tools, u"Restore all default bindings and priorities", u"Reset All Shortcuts",
        base::BindRepeating(&SettingsView::ResetAllShortcuts, weak_.GetWeakPtr()))
        ->SetEnabled(shortcut_state_.first.empty());  // the line above says why
    if (!shortcut_status_.empty()) Label(tools, shortcut_status_, true);  // what Reset All did, under its row
    Row(tools, u"Installed extension shortcuts")->AddChildView(std::make_unique<ShortcutMoreButton>(browser_.get()));
    Header(u"Browser shortcuts");
    shortcut_rows_ = Card();
    shortcut_search_changed_ = search->AddTextChangedCallback(
        base::BindRepeating(&SettingsView::ShortcutQueryChanged, weak_.GetWeakPtr()));
    RenderShortcutRows();
  }
  // What the Shortcuts page was drawn from: why it can't save, and the file's keys.
  static std::pair<std::string, config::KeybindingsResolved> ShortcutPageState() {
    const ConfigService* service = ConfigService::Get();
    const config::KeybindingsResolved* keys = service ? service->keybindings_resolved() : nullptr;
    return {KeybindingsCannotSave(service), keys ? *keys : config::KeybindingsResolved()};
  }
  // The config service tells of every file: only a change of these draws the page again.
  void ShortcutFileChanged() {
    UpdateKeybindingsFile();
    if (keys_pane_) return;
    if (section_ == kPageShortcuts && (ShortcutPageState() != shortcut_state_ || MenuFileEntries::Get().resolved() != shortcut_menus_)) QueueSelect(kPageShortcuts);
  }
  void EditShortcut(int command, std::u16string title) {
    if (!browser_ || !GetWidget() || (shortcut_dialog_ && !shortcut_dialog_->IsClosed())) return;
    ui::Accelerator key;
    const auto binding = ShortcutBinding(command, &key)
        ? std::make_optional(key) : std::nullopt;
    auto dialog = std::make_unique<views::DialogDelegate>();
    dialog->set_margins(gfx::Insets());
    dialog->SetContentsView(std::make_unique<ShortcutEditor>(browser_.get(), command,
        std::move(title), binding, dialog.get(), GetWidget()));
    auto* widget = constrained_window::CreateBrowserModalDialogViews(
        std::move(dialog), GetWidget()->GetNativeWindow());
    shortcut_dialog_ = widget->GetWeakPtr();
    widget->Show();
  }
  void PreviewsSettings() {
    if (!browser_ || !GetWidget() || (previews_dialog_ && !previews_dialog_->IsClosed())) return;
    auto dialog = std::make_unique<views::DialogDelegate>();
    dialog->SetTitle(u"Previews");
    dialog->set_margins(views::LayoutProvider::Get()->GetDialogInsetsForContentType(views::DialogContentType::kControl, views::DialogContentType::kControl));
    dialog->SetModalType(ui::mojom::ModalType::kWindow);
    dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kOk));
    dialog->SetShowCloseButton(true);
    dialog->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Done");
    auto contents = std::make_unique<views::View>();
    contents->SetPreferredSize(gfx::Size(430, 130));
    contents->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), 10));
    Bool(contents.get(), u"Folders", ProfilePrefs(), kFolderPreviews)->SetID(2199);
    Label(contents.get(), u"Hover a folder or use its search button to find and open pinned tabs, including nested folders.", true);
    dialog->SetContentsView(std::move(contents));
    auto* widget = constrained_window::CreateBrowserModalDialogViews(std::move(dialog), GetWidget()->GetNativeWindow());
    previews_dialog_ = widget->GetWeakPtr();
    widget->Show();
  }
  void ResetAllShortcuts() {
    if (!browser_ || !GetWidget() || (shortcut_dialog_ && !shortcut_dialog_->IsClosed())) return;
    auto model = ui::DialogModel::Builder().SetTitle(u"Reset all shortcuts?")
        .AddParagraph(ui::DialogModelLabel(u"Restore the default shortcuts on this computer. Shortcuts under [all] in keybindings.toml stay as written."))
        .AddOkButton(base::BindOnce([](base::WeakPtr<SettingsView> view) {
          if (!view || !view->browser_) return;
          config::KeybindingsChange change;
          change.kind = config::KeybindingsChange::Kind::kResetAll;
          SaveKeybindings(ConfigService::Get(), g_browser_process->local_state(), std::move(change), {},
              base::BindOnce(&SettingsView::ShortcutsWereReset, view));
        }, weak_.GetWeakPtr()), ui::DialogModel::Button::Params().SetLabel(u"Reset"))
        .AddCancelButton(base::DoNothing()).Build();
    shortcut_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  void ShortcutsWereReset(config::KeybindingsSaved result) {
    shortcut_status_ = result.ok ? u"All shortcuts reset." : DescribeKeybindingsResult(result);
    QueueSelect(kPageShortcuts);
  }
  void EssentialShortcuts() {
    if (!browser_ || !GetWidget() || (essential_dialog_ && !essential_dialog_->IsClosed())) return;
    ui::DialogModel::Builder model;
    model.SetTitle(u"Essential shortcuts");
    for (const auto& [id, explanation] : std::vector<std::pair<int, std::u16string>>{
        {IDC_WINDOW_PIN_TAB, u"Pin / Unpin Tab — save or unsave this page’s URL in the sidebar."},
        {IDC_CLOSE_TAB, u"Archive Tab — close an ordinary tab, or retain a saved pin for reopening."},
        {kToggleSidebarCommand, u"Show / Hide Sidebar — change sidebar visibility without closing tabs."},
        {kClearTodayCommand, u"Clear Today — close eligible unpinned tabs in the active Space."},
        {kCopyCleanURLCommand, u"Copy Clean URL — copy the page URL without known tracking parameters."},
        {kCopyMarkdownLinkCommand, u"Copy URL as Markdown — copy the page title and cleaned URL as a link."},
        {kCommandBarCommand, u"Open Command Bar — search or enter a URL to open a tab in the current Space."},
        {kCommandBarCurrentURLCommand, u"Open Command Bar with Current URL — edit and go to the page’s address."}}) {
      ui::Accelerator accelerator;
      auto text = explanation;
      if (ShortcutBinding(id, &accelerator)) text = accelerator.GetShortcutText() + u"  " + text;
      model.AddParagraph(ui::DialogModelLabel(text));
    }
    auto built = model.AddOkButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Done")).Build();
    essential_dialog_ = constrained_window::ShowBrowserModal(std::move(built), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  // Shows a page; `record` adds it to the pages Back and Forward walk (not when this is Back or Forward, or a page redrawn where it is).
  void Select(size_t section, size_t sub = 0, bool record = true) {
    if (!browser_) return;
    if (section >= kSections.size()) return;
    const bool moved = section != section_ || sub != sub_;
    if (record && (history_.empty() || history_[history_index_].section != section || history_[history_index_].sub != sub)) {
      if (!history_.empty()) history_.resize(history_index_ + 1);
      history_.push_back({section, sub});
      history_index_ = history_.size() - 1;
    }
    section_ = section;
    sub_ = sub;
    const std::u16string page_title = sub == 1 && section == kPageProfiles ? LocalProfileDisplayName(browser_->GetProfile()) : std::u16string(kSections[section]);
    title_->SetText(page_title);
    dialog_->SetTitle(std::u16string(kSections[section]));
    if (GetWidget()) GetWidget()->UpdateWindowTitle();
    for (size_t i = 0; i < buttons_.size(); ++i) buttons_[i]->SetSelected(i == section);
    back_->SetEnabled(history_index_ > 0);
    forward_->SetEnabled(history_index_ + 1 < history_.size());
    // A page drawn again where it is keeps its place in the scroll.
    const int scroll_y = (moved || !scroll_) ? 0 : scroll_->GetVisibleRect().y();
    if (moved && section == kPageAdvanced) snapshots_stale_ = true;
#if !BUILDFLAG(IS_WIN)
    if (moved && section == kPageMods) code_waiting_requested_ = false;  // listed again each time the page is opened
#endif
#if !BUILDFLAG(IS_WIN)
    if (moved && section == kPageAdvanced) script_log_stale_ = true;
#endif
    shortcut_search_changed_ = {};
    shortcut_search_ = nullptr;
    shortcut_rows_ = nullptr;
    shortcut_count_ = nullptr;
    default_title_ = nullptr;
    default_detail_ = nullptr;
    default_button_ = nullptr;
    last_header_ = nullptr;
    theme_section_ = nullptr;
#if BUILDFLAG(IS_MAC)
    // A page drawn again keeps the focus on the move's card.
    const bool move_focused = hosted_move_wants_focus_ || (hosted_move_card_ && hosted_move_card_->HasFocusWithin());
    const std::optional<crescent::hosted_move::Button> move_button = hosted_move_card_ ? hosted_move_card_->FocusedButton() : std::nullopt;
    hosted_move_card_ = nullptr;
#endif
    // So do the tabs of the Shortcuts page: the one that was chosen has it.
    const views::View* const focused = GetFocusManager() ? GetFocusManager()->GetFocusedView() : nullptr;
    const bool tab_focused = shortcut_tabs_ && focused && shortcut_tabs_->Contains(focused);
    shortcut_tabs_ = nullptr;
    keys_pane_ = nullptr;
    keys_text_subscription_ = {};
    // And the Mode row: switching the mode draws the page again.
    const views::View* const mode_row = moved ? nullptr : body_->GetViewByID(kModeSettingViewId);
    const bool mode_focused = mode_row && mode_row->HasFocus();
#if !BUILDFLAG(IS_WIN)
    // And the card of entry sync, which is drawn again whenever something arrives, and when a question is answered.
    int entry_sync_focused = 0;
    for (int id = kEntrySyncSwitchViewId; id <= kEntrySyncLastViewId; ++id) {
      const views::View* const control = moved ? nullptr : body_->GetViewByID(id);
      if (control && control->HasFocus()) entry_sync_focused = id;
    }
    // A button of a command keeps it only while its own question is there: Return on what came into its place would install another command.
    const std::pair<int64_t, int> command_focused = moved ? std::pair<int64_t, int>() : FocusedCommand();
    if (const views::View* const more = moved ? nullptr : body_->GetViewByID(kEntrySyncMoreCommandsViewId); more && more->HasFocus()) entry_sync_focused = kEntrySyncMoreCommandsViewId;
    commands_shown_.clear();
    command_rows_ = 0;
    FollowNothing();
    if (moved) commands_from_ = 0;
#endif
    body_->RemoveAllChildViews();
    switch (section) {
      case kPageGeneral: GeneralPage(); break;
      case kPageAccount: AccountPage(); break;
      case kPageTabs: TabsPage(); break;
      case kPagePrivacy: PrivacyPage(); break;
      case kPageProfiles:
        if (sub == 1) ProfilePage();
        else ProfilesPage();
        break;
      case kPageLinks: LinksPage(); break;
      case kPageShortcuts:
        if (sub == 1) KeybindingsFile();
        else Shortcuts();
        break;
      case kPageAdvanced: AdvancedPage(); break;
      case kPageSuperBoosts: SuperBoostsPage(); break;
      case kPageMods: ModsPage(); break;
      case kPagePages: PagesPage(); break;
      default: Icons(); break;
    }
    InvalidateLayout();
    if (GetWidget()) GetWidget()->LayoutRootViewIfNecessary();
    if (scroll_) scroll_->ScrollToOffset(gfx::PointF(0, scroll_y));
    if (tab_focused && shortcut_tabs_ && sub_ < shortcut_tabs_->children().size()) shortcut_tabs_->children()[sub_]->RequestFocus();
    if (views::View* const again = mode_focused ? body_->GetViewByID(kModeSettingViewId) : nullptr) again->RequestFocus();
#if !BUILDFLAG(IS_WIN)
    if (command_focused.first) entry_sync_focused = ControlOfCommand(command_focused);
    if (entry_sync_focused) FocusEntrySync(entry_sync_focused);
#endif
#if BUILDFLAG(IS_MAC)
    if (move_focused && hosted_move_card_) {
      hosted_move_wants_focus_ = false;
      hosted_move_card_->TakeFocus(move_button);
    }
#endif
  }
  void GoBack() {
    if (history_index_ == 0) return;
    --history_index_;
    Select(history_[history_index_].section, history_[history_index_].sub, /*record=*/false);
  }
  void GoForward() {
    if (history_index_ + 1 >= history_.size()) return;
    ++history_index_;
    Select(history_[history_index_].section, history_[history_index_].sub, /*record=*/false);
  }
  void GeneralPage() {
    DefaultBrowserRow();
    Header(u"Help");
    auto* help = Card();
    Action(help, u"Look, import, privacy and shortcuts", u"Welcome to Crescent Browser…",
           base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
             if (browser) ShowCrescentWelcome(browser.get());
           }, browser_));
    Action(help, u"Tabs and folders, the command bar, Split View", u"Getting Started…",
           base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
             if (browser) ShowCrescentGuide(browser.get());
           }, browser_));
    Header(u"Updates");
    Action(Card(), u"Crescent updates", u"About Crescent", Page("help"));
  }
  // Opt-in theme sync (issue #281; crescent/theme_sync_browser.h): the switch, which is this computer's own, what is not synced and why, and the question before
  // every synced theme is deleted from the person's other computers.
  void ThemeSyncCard() {
    if (browser_->GetProfile()->IsOffTheRecord() || browser_->GetProfile()->IsGuestSession()) return;
    PrefService* local = g_browser_process->local_state();
    if (!local || !local->FindPreference(kSyncThemesPref)) return;
    if (!theme_sync_subscription_) {
      theme_sync_subscription_ = SubscribeThemeSync(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
          },
          weak_.GetWeakPtr()));
    }
    Header(u"Theme sync");
    auto* card = Card();
    auto* toggle = Bool(card, kThemeSyncSwitchName, local, kSyncThemesPref);
    const ThemeSyncHost::View state = ThemeSyncState();
    // The link's state is not an input to the switch: a pause never disables or hides it (design 5.1). Only a switch controlled by a settings.toml that cannot be written is
    // disabled by Bool(), as everywhere (file_settings.cc), and that is turned off in the file.
    if (const std::u16string unavailable = ThemeSyncUnavailableReason(); !unavailable.empty()) {
      if (!ThemeSyncSwitchEnabled(/*unavailable=*/true, local->GetBoolean(kSyncThemesPref))) toggle->SetEnabled(false);  // it can always be switched off
      Note(card, unavailable);
    }
    // The account link (config_link_text.h): the note, and under a pause the one question with its button. The switch above stays: it can always be turned off.
    const ConfigLinkTexts link = ConfigLinkTextsFor(ThemeSyncLinkText(state, ProfileAccountId()));
    if (!link.note.empty()) Note(card, link.note);
    if (!link.button.empty()) Action(card, link.row, link.button, base::BindRepeating(&SettingsView::ConfirmMoveThemes, weak_.GetWeakPtr()));
    // While paused nothing is synced: no standing lines and no question about deleting.
    if (!sync::ConfigLinkPauses(state.link)) {
      if (!state.problem.empty()) Note(card, base::UTF8ToUTF16(state.problem));
      if (!state.ask_delete.empty()) {
        Note(card, u"Every synced theme is gone from this computer: " + base::UTF8ToUTF16(base::JoinString(state.ask_delete, ", ")) +
                       u". Delete them from your other computers too?");
        Action(card, u"Remove them everywhere. Copies are kept.", u"Delete everywhere", ThemeSyncDeleteEverywhereAnswer());
        Action(card, u"Put them back on this computer.", u"Bring them back", base::BindRepeating(&ThemeSyncBringBack));
      }
      for (const auto& [id, standing] : state.standings) {
        if (const std::string text = sync::ThemeReasonText(standing.reason, id); !text.empty()) Note(card, base::UTF8ToUTF16(text));
      }
    }
    Label(body_,
          u"With this on, your own themes are the same on your computers, and one you delete is deleted on all of them. Replaced and deleted themes are kept in theme-backups, "
          u"in your config folder. Linked theme folders stay on this computer.",
          true);
  }

#if !BUILDFLAG(IS_WIN)
  // One answer of the card below. The focus stays on it when the page is drawn again, and what it is about can be heard: its name alone does not say which settings.
  void EntrySyncButton(views::View* button, int id, const std::vector<sync::EntryShown>& asked) {
    button->SetID(id);
    button->GetViewAccessibility().SetDescription(base::UTF8ToUTF16(sync::EntryAnswerDescription(asked)));
  }
  // Which word of the command that `entry` would write does something else here, as things are now.
  config::CommandWord WordInTheWay(const sync::EntryShown& entry) const {
    const std::optional<config::CommandEntry> command = sync::EntryCommandOf(entry, CommandSiteNormalizer());
    if (!command || command->aliases.empty()) return config::CommandWord();
    const ConfigService* const service = ConfigService::Get();
    const config::CommandsResolved* const commands = service ? service->commands_resolved() : nullptr;
    const config::MenusResolved* const menus = service ? service->menus_resolved() : nullptr;
    if (!commands || !menus) return config::CommandWord{config::CommandWord::Taken::kNotKnown, command->aliases.front()};
    std::vector<config::MenuWord> menu_words;
    for (const config::MenuNode& node : menus->nodes) {
      for (const std::string& alias : node.aliases) menu_words.push_back({alias, node.command});
    }
    const config::WordFold as_the_bar = [](std::string_view word) { return base::UTF16ToUTF8(CommandBarFold(base::UTF8ToUTF16(word))); };
    return config::TakenWord(*command, SearchWordsNow(), commands->entries, menu_words, as_the_bar);
  }
  // While commands are shown, the page is drawn again when the search engines of an open Profile are loaded (SearchWordsNow has asked for them) or change: one of them can have taken a word, or
  // given it back. (A Profile that is opened later: OnProfileAdded.)
  void FollowSearchWords() {
    ProfileManager* const manager = g_browser_process->profile_manager();
    if (!manager) return;
    for (Profile* const profile : manager->GetLoadedProfiles()) {
      TemplateURLService* const engines = profile && profile->IsRegularProfile() ? TemplateURLServiceFactory::GetForProfile(profile) : nullptr;
      if (!engines) continue;
      if (!engines->loaded()) search_words_loaded_.push_back(engines->RegisterOnLoadedCallback(base::BindOnce(&SettingsView::CommandsMayDiffer, weak_.GetWeakPtr())));
      search_engines_watched_.push_back(std::make_unique<SearchEnginesWatch>(engines, base::BindOnce(&SettingsView::CommandsMayDiffer, weak_.GetWeakPtr())));
    }
  }
  // …and when a file of the config folder changes: a key, a menu, or local/commands.jsonc, of which the card says what it does with the id.
  void FollowCommandFiles() {
    if (ConfigService* const service = ConfigService::Get()) command_files_ = service->Subscribe(base::BindRepeating(&SettingsView::CommandsMayDiffer, weak_.GetWeakPtr()));
  }
  void FollowNothing() {
    search_words_loaded_.clear();
    search_engines_watched_.clear();
    command_files_ = base::CallbackListSubscription();
  }
  // After the dispatch that said so, since what is followed is made anew.
  void CommandsMayDiffer() {
    if (section_ == kPageAccount && !commands_shown_.empty()) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&SettingsView::UpdateCommands, weak_.GetWeakPtr()));
    }
  }
  // Makes the rows of the commands again, where they are, and only when they would say something else. Nothing else of the page is touched, so its fields keep the focus and what was typed.
  void UpdateCommands() {
    views::View* const toggle = section_ == kPageAccount && !commands_shown_.empty() ? body_->GetViewByID(kEntrySyncSwitchViewId) : nullptr;
    if (!toggle) return;
    const sync::EntryView state = EntrySyncState();
    FollowNothing();
    if (CommandsNow(sync::EntryCommandsAsked(state)) == commands_shown_) {
      FollowSearchWords();
      FollowCommandFiles();
      return;
    }
    const std::pair<int64_t, int> focused = FocusedCommand();
    const views::View* const more = body_->GetViewByID(kEntrySyncMoreCommandsViewId);
    const bool more_focused = more && more->HasFocus();
    views::View* const card = toggle->parent()->parent();  // the switch is in a row of it
    const size_t first = commands_from_row_;
    for (size_t i = 0; i < command_rows_; ++i) card->RemoveChildViewT(card->children()[first].get());
    const size_t below = card->children().size() - first;
    SyncedCommands(card, state);  // at the end; what was below them goes there again
    for (size_t i = 0; i < below; ++i) card->ReorderChildView(card->children()[first], card->children().size() - 1);
    commands_from_row_ = first;
    InvalidateLayout();
    if (GetWidget()) GetWidget()->LayoutRootViewIfNecessary();
    if (focused.first) FocusEntrySync(ControlOfCommand(focused));
    else if (more_focused) FocusEntrySync(kEntrySyncMoreCommandsViewId);
  }
  // The question whose button has the focus, and which of its two it is; no question: none has.
  std::pair<int64_t, int> FocusedCommand() const {
    for (size_t i = 0; i < 2 * commands_shown_.size(); ++i) {
      const views::View* const control = body_->GetViewByID(kEntrySyncCommandViewId + static_cast<int>(i));
      if (control && control->HasFocus()) return {commands_shown_[i / 2].entry.question_id, static_cast<int>(i % 2)};
    }
    return {};
  }
  int ControlOfCommand(const std::pair<int64_t, int>& focused) const {
    const auto place = std::ranges::find(commands_shown_, focused.first, [](const ShownCommand& shown) { return shown.entry.question_id; });
    return place == commands_shown_.end() ? kEntrySyncSwitchViewId : kEntrySyncCommandViewId + 2 * static_cast<int>(place - commands_shown_.begin()) + focused.second;
  }
  void FocusEntrySync(int id) {
    views::View* control = body_->GetViewByID(id);
    if (!control) control = body_->GetViewByID(kEntrySyncSwitchViewId);  // the question is gone
    if (control) control->RequestFocus();
  }
  void ShowMoreCommands(size_t from) {
    commands_from_ = from;
    QueueSelect(kPageAccount);
  }
  // The person's click on what writes a command here. Its words are looked at again: something else can have taken one since the card was drawn.
  void TakeSyncedCommand(const sync::EntryShown& entry) {
    if (WordInTheWay(entry).taken == config::CommandWord::Taken::kNo) {
      EntrySyncAnswer({entry}, /*use_here=*/false).Run();
    } else {
      QueueSelect(kPageAccount);  // the card says it now
    }
  }
  // A command that waits, and what its card says.
  struct ShownCommand {
    sync::EntryShown entry;
    sync::EntryCommandCard card;
    bool operator==(const ShownCommand&) const = default;
  };
  // Those of `asked` that the page shows, as things are now.
  std::vector<ShownCommand> CommandsNow(const std::vector<sync::EntryShown>& asked) const {
    const ConfigService* const service = ConfigService::Get();
    const config::Value* const keys = service ? service->merged(config::kKeybindingsFileName) : nullptr;
    const config::Value* const local = service ? service->merged(config::kLocalCommandsFileName) : nullptr;  // while the file is there
    const config::CommandsResolved* const commands = service ? service->commands_resolved() : nullptr;
    std::vector<ShownCommand> all;
    const size_t from = commands_from_ < asked.size() ? commands_from_ : 0;
    for (size_t i = from; i < std::min(asked.size(), from + static_cast<size_t>(kEntrySyncCommandsShown)); ++i) {
      const sync::EntryShown& entry = asked[i];
      const config::CommandWord word = WordInTheWay(entry);
      all.push_back({entry, sync::CardOfEntryCommand(entry, word, keys && config::NamesCommand(*keys, entry.id),
                                                     commands ? config::LocalCommandHere(local, commands->entries, entry.id) : config::LocalCommand::kNone, CommandSiteNormalizer())});
    }
    return all;
  }
  // Commands that wait, each with all that it does and its own two buttons. What is written is what is read here (EntrySyncAnswer holds for these versions only).
  void SyncedCommands(views::View* card, const sync::EntryView& state) {
    const std::vector<sync::EntryShown> asked = sync::EntryCommandsAsked(state);
    if (!asked.empty()) {
      FollowSearchWords();
      FollowCommandFiles();
    }
    if (commands_from_ >= asked.size()) commands_from_ = 0;  // those were answered
    commands_shown_ = CommandsNow(asked);
    commands_from_row_ = card->children().size();
    CommandRows(card, asked.size());
    command_rows_ = card->children().size() - commands_from_row_;
  }
  void CommandRows(views::View* card, size_t asked) {
    int at = kEntrySyncCommandViewId;
    for (const auto& [entry, shown] : commands_shown_) {
      for (const std::string& line : shown.lines) Note(card, base::UTF8ToUTF16(line));
      if (!shown.take.empty()) {
        EntrySyncButton(Action(card, base::UTF8ToUTF16(shown.take_row), base::UTF8ToUTF16(shown.take), base::BindRepeating(&SettingsView::TakeSyncedCommand, weak_.GetWeakPtr(), entry)), at, {entry});
      }
      EntrySyncButton(Action(card, base::UTF8ToUTF16(shown.leave_row), base::UTF8ToUTF16(shown.leave), EntrySyncAnswer({entry}, /*use_here=*/true)), at + 1, {entry});
      at += 2;
    }
    if (asked <= static_cast<size_t>(kEntrySyncCommandsShown)) return;
    const size_t end = commands_from_ + commands_shown_.size();
    const bool last = end == asked;
    auto* more = Action(card, u"Commands " + base::NumberToString16(commands_from_ + 1) + u" to " + base::NumberToString16(end) + u" of the " + base::NumberToString16(asked) + u" that wait.",
                        last ? u"Show the first ones" : u"Show the next ones", base::BindRepeating(&SettingsView::ShowMoreCommands, weak_.GetWeakPtr(), last ? size_t{0} : end));
    more->SetID(kEntrySyncMoreCommandsViewId);
  }
  // "Sync my customizations" (docs/plans/v0.2/entry-sync.md 6; crescent/entry_sync_host.h): the switch, which no file has, what syncs and what does not and why, and the two questions.
  // Every text and both questions come from native/core/sync/entry_host.h.
  void EntrySyncCard() {
    if (browser_->GetProfile()->IsOffTheRecord() || browser_->GetProfile()->IsGuestSession()) return;
    PrefService* local = g_browser_process->local_state();
    if (!local || !local->FindPreference(kSyncCustomizationsPref)) return;
    Header(u"Customizations");
    auto* card = Card();
    auto* toggle = Bool(card, kEntrySyncSwitchName, local, kSyncCustomizationsPref);
    toggle->SetID(kEntrySyncSwitchViewId);
    if (const std::u16string unavailable = EntrySyncUnavailableReason(); !unavailable.empty()) {
      if (!local->GetBoolean(kSyncCustomizationsPref)) toggle->SetEnabled(false);  // it can always be switched off
      Note(card, unavailable);
    }
    // The account link is one for both switches. Theme sync's card has its note and its question while that one is on.
    const ThemeSyncHost::View link_state = ThemeSyncState();
    if (link_state.link_on && !link_state.on) {
      const ConfigLinkTexts link = ConfigLinkTextsFor(ThemeSyncLinkText(link_state, ProfileAccountId()));
      if (!link.note.empty()) Note(card, link.note);
      if (!link.button.empty()) Action(card, link.row, link.button, base::BindRepeating(&SettingsView::ConfirmMoveThemes, weak_.GetWeakPtr()));
      if (link.note.empty() && !link_state.problem.empty()) Note(card, base::UTF8ToUTF16(link_state.problem));
    }
    const sync::EntryView state = EntrySyncState();
    const bool paused = state.on && (state.paused || link_state.move_unconfirmed);
    if (!paused) {
      for (const std::string& count : base::SplitString(sync::EntryCountText(state), "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) Note(card, base::UTF8ToUTF16(count));
      using Question = sync::EntryStep::Question;
      // Each kind asks for itself: what is chosen for a setting says nothing of a rule.
      int at = 0;
      for (const sync::EntryKind kind :
           {sync::EntryKind::kSetting, sync::EntryKind::kRule, sync::EntryKind::kMenu, sync::EntryKind::kPanel, sync::EntryKind::kWidget, sync::EntryKind::kMode}) {
        const std::u16string file = kind == sync::EntryKind::kMode ? std::u16string(u"modes/") : base::UTF8ToUTF16(sync::EntryFileName({kind, std::string()}));
        if (const std::vector<sync::EntryShown> asked = sync::EntriesAsked(state, Question::kDiffers, kind); !asked.empty()) {
          Note(card, base::UTF8ToUTF16(sync::EntryQuestionText(asked)));
          EntrySyncButton(Action(card, u"Change them on this computer.", u"Use the others’", EntrySyncAnswer(asked, /*use_here=*/false)), at + kEntrySyncUseOthersViewId, asked);
          EntrySyncButton(Action(card, u"Change them on your other computers.", u"Use this computer’s", EntrySyncAnswer(asked, /*use_here=*/true)), at + kEntrySyncUseHereViewId, asked);
        }
        if (const std::vector<sync::EntryShown> asked = sync::EntriesAsked(state, Question::kGone, kind); !asked.empty()) {
          Note(card, base::UTF8ToUTF16(sync::EntryQuestionText(asked)));
          EntrySyncButton(Action(card, u"Take them out of " + file + u" everywhere.", u"Remove on all computers", EntrySyncAnswer(asked, /*use_here=*/true)), at + kEntrySyncRemoveViewId, asked);
          EntrySyncButton(Action(card, u"Write them into " + file + u" here again.", u"Put them back", EntrySyncAnswer(asked, /*use_here=*/false)), at + kEntrySyncPutBackViewId, asked);
        }
        at += kEntrySyncFileViewIds;
      }
      SyncedCommands(card, state);
      for (const std::string& line : sync::EntryLines(state)) Note(card, base::UTF8ToUTF16(line));
    }
    // Also with the switch off: what arrived before is still in menus.toml.
    if (const std::string renamed = MenuFileEntries::Get().ArrivedOverrides(); !renamed.empty()) Note(card, base::UTF8ToUTF16(renamed));
    Label(body_,
          u"With this on, the looks you set in settings.toml, your rules in rules.toml, your commands in commands.jsonc, your menus in menus.toml, the panels and widgets of your mods in layout.toml and your modes are the same on your "
          u"computers. Which mode is on, and whether a panel opens at the start, is up to each computer. "
          u"A command from another computer waits until you add it here. When you take one out, Crescent asks before it removes it from your other computers. Nothing in the folder local is sent, and nothing that names a program, a path or a secret. Replaced files are kept in config-backups, in your config folder, and Changes can undo what arrived. What was already sent stays on your other "
          u"computers when you turn this off.",
          true);
  }
#endif

  // Every boost folder of superboosts/ in the config folder: what it is for, why it is as it is, and its switch (crescent/superboost_policy.h). The Library's Boosts for a site are
  // separate. A Private or Guest window has no SuperBoosts.
  void SuperBoostsPage() {
    SuperBoostService* service = SuperBoostService::Get(browser_->GetProfile());
    if (!service) {
      Label(Card(), u"SuperBoosts aren’t available in private and Guest windows.", true);
      return;
    }
    if (!superboost_subscription_) {
      superboost_subscription_ = service->engine()->Subscribe(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (view && view->section_ == kPageSuperBoosts) view->QueueSelect(kPageSuperBoosts);
          },
          weak_.GetWeakPtr()));
    }
    const std::shared_ptr<const SuperBoostSnapshot> snapshot = service->engine()->snapshot();
    const ConfigService* config = ConfigService::Get();
    const bool may_write = config && config->may_change_files();
    Label(body_, u"Each folder in superboosts/ in your config folder is a SuperBoost. Looks saved for a site in Library › Boosts are separate, and both apply.", true);
    if (!snapshot->folder_error.empty()) Note(Card(), base::UTF8ToUTF16(snapshot->folder_error));
    // In safe mode the config folder is not read, so there is no boost to list, and none of their scripts runs.
    if (crescent::SafeModeNow().on) Note(Card(), u"Safe mode: SuperBoosts and their scripts are off.");
    if (snapshot->statuses.empty()) Note(Card(), u"No SuperBoosts yet.");
    for (const SuperBoostStatus& status : snapshot->statuses) {
      // A folder that was skipped for its name has no entry, and so no switch.
      const SuperBoostEntry* entry = snapshot->Find(status.id);
      auto* card = Card();
      const std::u16string name = base::UTF8ToUTF16(status.name.empty() ? status.id : status.name);
      auto* row = Row(card, name);
      const std::string state = SuperBoostStateText(status.state);
      row->AddSubtitle(base::UTF8ToUTF16(entry ? SuperBoostSitesText(entry->file) + " · " + state : state));
      std::string block;
      if (entry) {
        block = SuperBoostSwitchBlock(*snapshot, *entry, may_write);
        auto* toggle = row->AddChildView(std::make_unique<SettingsSwitch>());
        StyleToggle(toggle);
        toggle->GetViewAccessibility().SetName(u"SuperBoost " + name);
        toggle->SetIsOn(entry->file.enabled);
        toggle->SetEnabled(block.empty());
        toggle->SetCallback(base::BindRepeating(&SettingsView::SwitchSuperBoost, weak_.GetWeakPtr(), status.id, status.toml_seen, base::Unretained(toggle)));
      }
      if (!status.message.empty()) Note(card, base::UTF8ToUTF16(status.message));
      if (!block.empty()) Note(card, base::UTF8ToUTF16(block));
      // The Scripts switch: separate from the boost's own, kept in this Profile.
      const SuperBoostScriptRow scripts = entry ? SuperBoostScriptRowFor(*entry, service->engine()->script_gate()) : SuperBoostScriptRow();
      if (scripts.shown) {
        auto* script_row = Row(card, u"Scripts");
        script_row->AddSubtitle(base::UTF8ToUTF16(scripts.summary));
        auto* toggle = script_row->AddChildView(std::make_unique<SettingsSwitch>());
        StyleToggle(toggle);
        toggle->GetViewAccessibility().SetName(u"Scripts of " + name);
        toggle->SetIsOn(scripts.on);
        toggle->SetEnabled(scripts.on || scripts.block.empty());
        toggle->SetCallback(base::BindRepeating(&SettingsView::SwitchSuperBoostScripts, weak_.GetWeakPtr(), status.id, scripts.seen, base::Unretained(toggle)));
        Note(card, base::UTF8ToUTF16(scripts.on || scripts.block.empty() ? scripts.status : scripts.block));
        if (scripts.on) Note(card, u"A change takes effect when a page is loaded again.");
      }
      if (entry) {
        Action(card, u"Its folder, with style.css and boost.toml", u"Edit CSS…",
               base::BindRepeating(&SettingsView::EditSuperBoost, weak_.GetWeakPtr(), status.id), u"Edit CSS of " + name);
      }
    }
  }
  void SwitchSuperBoost(const std::string& id, const std::string& seen, views::ToggleButton* button) {
    if (!browser_) return;
    // A write that fails puts the switch back as the file has it.
    SetSuperBoostEnabled(browser_.get(), id, button->GetIsOn(), seen, base::BindOnce(&SettingsView::SuperBoostWritten, weak_.GetWeakPtr()));
  }
  // The person's click on a boost's Scripts switch.
  void SwitchSuperBoostScripts(const std::string& id, const std::string& seen, views::ToggleButton* button) {
    SuperBoostService* service = browser_ ? SuperBoostService::Get(browser_->GetProfile()) : nullptr;
    const bool changed = service && service->SetScriptsOn(id, button->GetIsOn(), seen);
    if (!changed && browser_) ShowTextNotice(browser_.get(), u"Scripts not changed: the boost changed. Look again.");
    if (section_ == kPageSuperBoosts) QueueSelect(kPageSuperBoosts);
  }
  void SuperBoostWritten(bool written) {
    if (!written && section_ == kPageSuperBoosts) QueueSelect(kPageSuperBoosts);
  }
  void EditSuperBoost(const std::string& id) {
    if (browser_) OpenSuperBoostFolder(browser_->GetProfile(), id);
  }

  // Settings > Pages (v0.2 step 7, row 21): the person's pages with their state, which one a new tab opens now and why, and what comes next (crescent/start_slot.h decides the
  // words). What a page may fetch is allowed and taken back on the page itself.
  void PagesPage() {
    Profile* const profile = browser_->GetProfile();
    StartPages* const pages = StartPagesFor(profile);
    if (!pages) {
      Label(Card(), u"Your pages aren’t shown in private and Guest windows.", true);
      return;
    }
    Label(body_, u"Each folder in pages/ in your config folder is a page. pages.toml says which one a new tab opens, and when.", true);
    if (!pages_subscription_) {
      pages_subscription_ = pages->Subscribe(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (view && view->section_ == kPagePages) view->QueueSelect(kPagePages);
          },
          weak_.GetWeakPtr()));
    }
    if (!pages->read()) {
      Note(Card(), u"Looking…");
      return;
    }
    const PagesSettings shown = pages->Settings();
    auto* now = Card();
    Note(now, base::UTF8ToUTF16(shown.now));
    Note(now, base::UTF8ToUTF16(shown.why));
    Note(now, base::UTF8ToUTF16(shown.next));
    for (const std::string& note : shown.notes) Note(now, base::UTF8ToUTF16(note));
    if (!shown.problem.empty()) Note(Card(), base::UTF8ToUTF16(shown.problem));
    if (shown.rows.empty()) Note(Card(), u"No pages yet.");
    for (const PagesSettingsRow& page : shown.rows) {
      auto* card = Card();
      const std::u16string title = base::UTF8ToUTF16(page.title);
      auto* row = Row(card, title);
      row->AddSubtitle(base::UTF8ToUTF16(page.state));
      if (page.open) Action(card, u"Show it in a new tab", u"Open", base::BindRepeating(&SettingsView::OpenPage, weak_.GetWeakPtr(), page.id), u"Open " + title);
      if (page.folder) {
        Action(card, u"Its folder in your config folder", u"Open folder", base::BindRepeating(&SettingsView::OpenPageFolder, weak_.GetWeakPtr(), page.id), u"Open folder of " + title);
      }
    }
  }
  void OpenPage(const std::string& id) {
    if (!browser_) return;
    GURL url("chrome://crescent-page/" + id);
    if (id.starts_with("mod:")) {
      const ModStartAddresses mods = ModStartPagesOf(browser_->GetProfile()->GetPath().AsUTF8Unsafe());
      const auto found = mods.find(id.substr(4));
      if (found == mods.end()) return;
      url = GURL(found->second);
    }
    NavigateParams params(browser_.get(), url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
    params.disposition = WindowOpenDisposition::kNewForegroundTab;
    Navigate(&params);
  }
  void OpenPageFolder(const std::string& id) {
    const ConfigService* config = ConfigService::Get();
    if (!browser_ || !config) return;
    platform_util::OpenItem(browser_->GetProfile(), config->config_folder().AppendASCII(config::kPagesFolderName).Append(base::FilePath::FromUTF8Unsafe(id)),
                            platform_util::OPEN_FOLDER, base::DoNothing());
  }

  // Settings > Mods (docs/plans/v0.2/themes-boosts-mods.md, B1 and B5): every folder of mods/ with what the engine knows of it. mods_page.h says what each row shows and what its
  // buttons may do; a mod is turned on only in the prompt (code_trust_prompt.h), by a person's press.
  void ModsPage() {
#if BUILDFLAG(IS_WIN)
    Label(Card(), u"Mods aren’t available on Windows yet.", true);
#else
    Profile* const profile = browser_->GetProfile();
    if (!profile->IsRegularProfile()) {
      Label(Card(), u"Mods aren’t available in private and Guest windows.", true);
      return;
    }
    Label(body_, u"Each folder in mods/ in your config folder is a mod. A mod is off until you turn it on here, and each Profile has its own switch.", true);
    const ConfigService* config = ConfigService::Get();
    if (config && config->safe_mode_on()) Note(Card(), u"Safe mode is on: no mod runs.");
    ModsEngine* const engine = ModsEngine::ForProfile(profile->GetPath());
    if (engine && !mods_subscription_) {
      mods_subscription_ = engine->AddChangedCallback(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (view && view->section_ == kPageMods) view->QueueSelect(kPageMods);
          },
          weak_.GetWeakPtr()));
    }
    if (!engine || !engine->has_scan()) {
      Note(Card(), u"Looking…");
    } else {
      if (!engine->scan_problem().empty()) Note(Card(), base::UTF8ToUTF16(engine->scan_problem()));
      const std::vector<config::ModPageFacts> mods = engine->PageFacts();
      if (mods.empty()) Note(Card(), u"No mods yet. `crescent mods new <id>` makes one.");
      for (const config::ModPageFacts& facts : mods) ModCard(config::BuildModPageRow(facts));
    }
    if (!mods_result_.empty()) Label(body_, base::UTF8ToUTF16(mods_result_), true);
    CodeFromElsewhereCard();
#endif
  }
#if !BUILDFLAG(IS_WIN)
  void ModCard(const config::ModPageRow& mod) {
    auto* card = Card();
    const std::u16string title = base::UTF8ToUTF16(mod.title);
    auto* row = Row(card, title);
    row->AddSubtitle(base::UTF8ToUTF16(mod.detail));
    auto* toggle = row->AddChildView(std::make_unique<SettingsSwitch>());
    StyleToggle(toggle);
    toggle->GetViewAccessibility().SetName(u"Mod " + title);
    toggle->SetIsOn(mod.switch_on);
    toggle->SetEnabled(mod.switch_enabled);
    toggle->SetCallback(base::BindRepeating(&SettingsView::SwitchMod, weak_.GetWeakPtr(), mod.id, base::Unretained(toggle)));
    if (!mod.state.empty()) Note(card, base::UTF8ToUTF16(mod.state));
    if (!mod.problem.empty()) Note(card, base::UTF8ToUTF16(mod.problem));
    if (mod.review) {
      Action(card, u"Read what it asks for now", u"Review…", base::BindRepeating(&SettingsView::TurnOnMod, weak_.GetWeakPtr(), mod.id), u"Review " + title);
    }
    if (mod.show_files) {
      Action(card, u"What is in its folder", u"Show files", base::BindRepeating(&SettingsView::ShowFilesOfMod, weak_.GetWeakPtr(), mod.id), u"Show files of " + title);
    }
    if (mod.open_folder) {
      Action(card, u"Its folder in your config folder", u"Open folder", base::BindRepeating(&SettingsView::OpenModFolder, weak_.GetWeakPtr(), mod.id), u"Open folder of " + title);
    }
  }
  // Off needs no question. On is only ever asked in the prompt: the switch goes back until the mod is on.
  void SwitchMod(const std::string& id, views::ToggleButton* toggle) {
    if (!browser_) return;
    if (toggle->GetIsOn()) {
      toggle->SetIsOn(false);
      TurnOnMod(id);
      return;
    }
    if (ModsEngine* const engine = ModsEngine::ForProfile(browser_->GetProfile()->GetPath())) engine->TurnOff(id, base::OnceClosure());
  }
  void TurnOnMod(const std::string& id) {
    if (!browser_) return;
    ReviewModTurnOn(browser_.get(), id, base::BindRepeating([](base::WeakPtr<SettingsView> view) { return !!view; }, weak_.GetWeakPtr()),
                    base::BindOnce(&SettingsView::ModSaid, weak_.GetWeakPtr()));
  }
  void ShowFilesOfMod(const std::string& id) {
    if (!browser_) return;
    ShowModFiles(browser_.get(), id, base::BindRepeating([](base::WeakPtr<SettingsView> view) { return !!view; }, weak_.GetWeakPtr()),
                 base::BindOnce(&SettingsView::ModSaid, weak_.GetWeakPtr()));
  }
  void ModSaid(std::string said) {
    mods_result_ = std::move(said);
    if (section_ == kPageMods) QueueSelect(kPageMods);
  }
  void OpenModFolder(const std::string& id) {
    const ConfigService* config = ConfigService::Get();
    if (!browser_ || !config) return;
    platform_util::OpenItem(browser_->GetProfile(), config->config_folder().AppendASCII(config::kModsFolderName).Append(base::FilePath::FromUTF8Unsafe(id)),
                            platform_util::OPEN_FOLDER, base::DoNothing());
  }
#endif

  // This window's Profile's account while it is signed in; "" when it is not, or the account service has not told its id yet.
  std::string ProfileAccountId() {
    auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile());
    return account && account->View().kind == cloud::AccountView::Kind::kSignedIn ? account->AccountId() : std::string();
  }
  // The question's dialog (docs/plans/v0.2/sync-phase-1.md 5.1). It names the party in use now; `Sync` checks that it still is the one before anything is written. Cancel is the
  // default button: Return does not move anyone's themes.
  void ConfirmMoveThemes() {
    if (!browser_ || !GetWidget() || (config_dialog_ && !config_dialog_->IsClosed())) return;
    const ThemeSyncHost::View state = ThemeSyncState();
    const ConfigLinkTexts link = ConfigLinkTextsFor(ThemeSyncLinkText(state, ProfileAccountId()));
    if (link.button.empty() || state.party_vault.empty()) return;  // nothing is paused, or no Hub answered
    const sync::ConfigParty named{state.party_account, state.party_vault};
    auto model = ui::DialogModel::Builder().SetTitle(link.dialog_title)
        .AddParagraph(ui::DialogModelLabel(link.dialog_paragraph))
        .AddOkButton(base::BindOnce(&SettingsView::MoveThemes, weak_.GetWeakPtr(), named), ui::DialogModel::Button::Params().SetLabel(link.dialog_ok))
        .AddCancelButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(link.dialog_cancel))
        .OverrideDefaultButton(ui::mojom::DialogButton::kCancel).Build();
    config_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  // `Sync` was pressed for the party `named`. If it is no longer the party in use, nothing is written and the card is drawn again.
  // The answer comes later, once the owner is on disk (ThemeSyncHost::MoveToParty).
  void MoveThemes(sync::ConfigParty named) {
    ThemeSyncMove(named, base::BindOnce(&SettingsView::MovedThemes, weak_.GetWeakPtr()));
  }
  void MovedThemes(ThemeSyncHost::MoveResult result) {
    if (result == ThemeSyncHost::MoveResult::kMoved) return;
    // Not moved: the card is drawn again. After kNotStored the host says why itself (View::move_unconfirmed: one sentence, no button, until Crescent is opened again).
    if (section_ == kPageAccount) QueueSelect(kPageAccount);
  }

  void AccountPage() {
    CloudAccountCard();
    vpn_card_mode_ = VpnCardMode::kNone;
#if BUILDFLAG(IS_MAC)
    // While the whole library is being moved its card stands in place of the sync cards: what they offer would collide with the move.
    if (!HostedMoveCards()) {
      // What a Crescent Cloud plan that ends asks comes first. It has its own ways to move the library, so the offer of a move stays away while there is such a plan.
      const bool plan = PlanEndCard();
      PhoneSyncCard();
      if (!plan) HostedMoveOfferCard();
      VpnCard();
      ThemeSyncCard();
      EntrySyncCard();
    }
#else
    if (phone_sync::kPhoneSyncAvailable) {
      PhoneSyncCard();  // (no VpnCard: the VPN route is only built on macOS, vpn_route.h)
      ThemeSyncCard();
#if !BUILDFLAG(IS_WIN)
      EntrySyncCard();
#endif
    }
#endif
    Header(u"Profile");
    Action(Card(), u"Your browsing Profile", u"Manage Profile…", Page("manageProfile"));
    Label(body_, u"Browse with local Profiles. Cookies and site storage stay on this device.", true);
  }
  void TabsPage() {
    auto* prefs = ProfilePrefs();
    Choice(Card(), u"Archive tabs after", kAutoArchiveHours,
        {u"12 hours (default)", u"24 hours", u"7 days", u"30 days", u"Never"}, {12,24,168,720,0});
    // Peek (crescent/peek.h): a card over the page; ⌘O makes it a tab.
    Header(u"Peek");
    auto* peek = Card();
    Bool(peek, u"Shift-click a link to open it in Peek", prefs, kPeekShiftClickPref);
    Bool(peek, u"Open links that leave a pinned tab’s site in Peek", prefs, kPeekLeavingPinsPref);
    Bool(peek, u"Open links and buttons that open a new tab in Peek", prefs, kPeekNewTabsPref);
    Choice(peek, u"Peek size", kPeekSizePref, {u"Compact", u"Standard", u"Large"},
           {static_cast<int>(PeekSize::kCompact), static_cast<int>(PeekSize::kStandard), static_cast<int>(PeekSize::kLarge)});
    Choice(peek, u"Dim the page behind", kPeekDimPref, {u"Off", u"Light", u"Standard", u"Strong"},
           {static_cast<int>(PeekDim::kNone), static_cast<int>(PeekDim::kLight), static_cast<int>(PeekDim::kStandard),
            static_cast<int>(PeekDim::kStrong)});
    Label(body_, PeekSettingsHint(CurrentShortcutText(browser_.get(), IDC_OPEN_FILE), CurrentShortcutText(browser_.get(), IDC_CLOSE_TAB)), true);
    Header(u"Sidebar and switching");
    auto* card = Card();
    Bool(card, u"Show the hidden sidebar from the window edge", prefs, kSidebarEdgeReveal);
    Label(card, EdgeRevealHint(CurrentShortcutText(browser_.get(), kToggleSidebarCommand)), true);
    Bool(card, TabSwitcherSettingsLabel(ThisShortcutPlatform()), prefs, kTabSwitcherPref);
    Label(card, TabSwitcherSettingsHint(ThisShortcutPlatform()), true);
#if BUILDFLAG(IS_MAC)
    Bool(card, u"Haptic feedback when reordering tabs", prefs, kReorderHaptics);
    Label(card, u"Requires compatible haptic hardware.", true);
    Bool(card, u"Play Crescent sound effects", prefs, kSoundEffects);
    Label(card, u"Plays a short sound when pinning or unpinning a tab.", true);
#endif
    Header(u"Pages");
    auto* pages = Card();
    Bool(pages, u"Automatic Picture in Picture", prefs, kAutomaticPiP);
    Bool(pages, u"Enable Shared Quotes when highlighting text", prefs, kSharedQuotes);
    Label(pages, u"Shows Copy Quote in the bar above the page while text is selected. The Copy URL as Quote shortcut also works when this is off. Copies text and a highlight link locally.", true);
    Header(u"Spaces");
    auto* spaces = Card();
    Action(spaces, u"Spaces organize tabs inside a Profile", u"Create Space…", Command(kCreateSpaceCommand));
    Action(spaces, u"Rename a Space without changing its tabs", u"Rename Space…", Command(kRenameSpaceCommand));
  }
  void PrivacyPage() {
    // Blocking ads, trackers and cookie banners (docs/plans/content-blocking-desktop.md D2): Arc's words, both on by default, one setting for every
    // Profile on this computer. The sites with blocking off are per Profile and are set with the shield in the address bar.
    // Only where the blocker is loaded and enabled in this Profile: otherwise the switches would promise protection nothing gives, and the card says so.
    Header(u"Content blocking");
    auto* blocking = Card();
    if (SettingsShowsSwitches(BlockerLoaded())) {
      auto* ads = Bool(blocking, BlockAdsAndTrackersTitle(), g_browser_process->local_state(), kBlockAdsAndTrackersPref);
      ads->SetID(2230);
      AddRowChip(ads, vector_icons::kAdIcon, SkColorSetRGB(226, 66, 56));
      auto* banners = Bool(blocking, BlockCookieBannersTitle(), g_browser_process->local_state(), kBlockCookieBannersPref);
      banners->SetID(2231);
      AddRowChip(banners, vector_icons::kCookieIcon, SkColorSetRGB(232, 133, 38));
      Label(blocking, BlockCookieBannersCaution(), true)->SetID(2232);
      std::u16string scope = BlockingSettingsScope();
      if (const std::string lists = BlockingPackInCharge(browser_->GetProfile()->GetOriginalProfile()); !lists.empty()) scope += u" Lists: " + base::UTF8ToUTF16(lists) + u".";
      Label(body_, scope, true)->SetID(2233);
    } else {
      Label(blocking, BlockingUnavailableNote(), true)->SetID(2234);
    }
    Header(u"Data");
    auto* data = Card();
    NavRow(data, u"Clear Browsing Data", u"Clear Browsing Data…", Page("clearBrowserData"));
    NavRow(data, u"Passwords", u"Passwords →", Command(IDC_VIEW_PASSWORDS));
    NavRow(data, u"Credit Cards", u"Credit Cards →", Page("payments"));
    NavRow(data, u"Autofill", u"Autofill →", Page("addresses"));
    NavRow(data, u"Notifications", u"Notifications →", Page("content/notifications"));
    NavRow(data, u"Privacy and Security", u"Privacy and Security →", Page("privacy"));
    NavRow(data, u"Site permissions, media and appearance", u"More Settings…", Page(""));
  }
  void NavRow(views::View* card, const std::u16string& title, const std::u16string& name, base::RepeatingClosure action) {
    card->AddChildView(std::make_unique<SettingsNavRow>(std::move(action), title, name, true));
  }
  void LinksPage() {
    Action(Card(), u"Which sites can open external applications", u"Protocol Handlers…", Page("handlers"));
    // Quick Window (crescent/quick_window.h): links from other apps.
    Header(u"Little Crescent");
    auto* quick = Card();
    Bool(quick, u"Open links from other apps in Little Crescent", ProfilePrefs(), kQuickWindowPref);
    Choice(quick, u"Close Little Crescent when left alone", kQuickWindowIdlePref,
           {u"Never", u"After 10 minutes", u"After 1 hour", u"After 12 hours"}, {0, 10, 60, 720});
    Label(quick, u"Its page goes to the Archive, in your window’s current Space, so nothing is lost.", true);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    Choice(quick, u"Open Little Crescent from any app with", kQuickWindowHotkeyPref,
           {u"Off", QuickWindowHotkeyLabel(QuickWindowHotkey::kControlOptionSpace), QuickWindowHotkeyLabel(QuickWindowHotkey::kControlOptionCommandSpace)}, {0, 1, 2});
    Label(quick, u"Opens a small window on the Start Page; type to search or enter an address. If another app already uses the keys, nothing happens.", true);
#endif
    QuickWindowSites(quick);
    // A Quick Window takes the platform's keys, not the person's bindings.
    Label(body_, QuickWindowSettingsHint(CurrentShortcutText(nullptr, IDC_OPEN_FILE), CurrentShortcutText(nullptr, IDC_CLOSE_TAB)), true);
    LinkRoutes();
  }
  void AdvancedPage() {
    Header(u"Quitting");
    auto* quitting = Card();
#if BUILDFLAG(IS_MAC)
    Bool(quitting, u"Warn before quitting", g_browser_process->local_state(), prefs::kConfirmToQuitEnabled);
#endif
    RestoreSessionControl(quitting);
    Choice(quitting, u"Startup options", prefs::kRestoreOnStartup,
        {u"Restore windows from previous session", u"Open a new tab", u"Open configured pages", u"Restore session and configured pages"},
        {SessionStartupPref::kPrefValueLast, SessionStartupPref::kPrefValueNewTab,
         SessionStartupPref::kPrefValueURLs, SessionStartupPref::kPrefValueLastAndURLs});
    Header(u"Previews");
    Action(Card(), u"Folder previews", u"Settings…", base::BindRepeating(&SettingsView::PreviewsSettings, weak_.GetWeakPtr()), u"Previews Settings…");
    Header(u"Translation");
    auto* translation = Card();
    Action(translation, u"Translation languages and site exceptions", u"Translation Settings…", Page("languages"));
    Action(translation, u"Reset translated-site prompts", u"Reset Prompts…", base::BindRepeating(&SettingsView::ResetTranslationPrompts, weak_.GetWeakPtr()));
    if (!translation_status_.empty()) Label(translation, translation_status_, true);
    Header(u"Export");
    auto* data = Card();
    Action(data, u"Export Data", u"Export…", base::BindRepeating(&SettingsView::ExportData, weak_.GetWeakPtr()), u"Export Data…");
    Label(data, u"Exports this Profile’s Spaces with their looks, folders, pinned pages, theme, settings, open tabs and the Archive (the closed tabs, with their titles and addresses) to a local JSON file. Import it again, here or on another computer, from Profiles › Import from Browser…, source Crescent.", true);
    Action(data, u"Export Bookmarks", u"Export…", base::BindRepeating(&SettingsView::ExportBookmarks, weak_.GetWeakPtr()), u"Export Bookmarks…");
    Label(data, u"Saves every Space’s pinned pages and folders, and your Favorites, as a bookmarks file any browser can import.", true);
    if (!export_status_.empty()) Label(data, export_status_, true);
    SnapshotsCard();
    Header(u"Performance");
    Action(Card(), u"Memory and energy use", u"Performance…", Page("performance"));
    ModeCard();
    ConfigFolderCard();
#if !BUILDFLAG(IS_WIN)
    ConfigChangesCard();
#endif
    CrashNoteCard();
    ProgramsCard();
    SecretsCard();
#if !BUILDFLAG(IS_WIN)
    ScriptsCard();
    SharedFilesCard();
#endif
  }
#if !BUILDFLAG(IS_WIN)
  // Settings > Advanced > Share your setup (docs/plans/v0.2/step-8.md, section 5; crescent/shared_files_dialog.h): the one place that opens the two dialogs.
  void SharedFilesCard() {
    if (browser_->GetProfile()->IsGuestSession() || browser_->GetProfile()->IsOffTheRecord()) return;
    Header(u"Share your setup");
    auto* card = Card();
    const std::u16string off = crescent::SharedFilesOff();
    auto* share = Action(card, u"Put themes, SuperBoosts, mods, commands and keys of yours in one file.", u"Share my setup…",
                         base::BindRepeating(&SettingsView::ShareMySetup, weak_.GetWeakPtr()));
    auto* open = Action(card, u"Look at a file somebody gave you, and add what you want from it.", u"Open a shared file…",
                        base::BindRepeating(&SettingsView::OpenASharedFile, weak_.GetWeakPtr()));
    share->SetEnabled(off.empty());
    open->SetEnabled(off.empty());
    shared_files_said_.SetView(Label(card, off.empty() ? kSharedFilesLine : off, true));
  }
  static constexpr char16_t kSharedFilesLine[] = u"Crescent sends nothing. Code from a shared file waits for your review and does not run before it.";
  void ShareMySetup() {
    if (browser_ && GetWidget()) crescent::ShareSetup(browser_, GetWidget()->GetWeakPtr(), base::BindRepeating(&SettingsView::SharedFilesSay, weak_.GetWeakPtr()));
  }
  void OpenASharedFile() {
    if (browser_ && GetWidget()) crescent::OpenSharedFile(browser_, GetWidget()->GetWeakPtr(), base::BindRepeating(&SettingsView::SharedFilesSay, weak_.GetWeakPtr()));
  }
  // In place: a new page would lose where the person is. The line is gone when another page is shown.
  void SharedFilesSay(const std::u16string& text) {
    auto* line = views::AsViewClass<views::Label>(shared_files_said_.view());
    if (!line) return;
    line->SetText(text.empty() ? std::u16string(kSharedFilesLine) : text);
    if (!text.empty()) GetViewAccessibility().AnnouncePolitely(text);
  }
  // Settings > Mods > Code from elsewhere (docs/plans/v0.2/themes-boosts-mods.md, B5): what waits in quarantine, and the one way out of it, the Review dialog with its Approve.
  // It is the only way for a boost's script and a script too.
  void CodeFromElsewhereCard() {
    if (!ConfigService::Get() || browser_->GetProfile()->IsGuestSession() || browser_->GetProfile()->IsOffTheRecord()) return;
    Header(u"Code from elsewhere");
    auto* card = Card();
    Label(card,
          u"Mods, SuperBoosts and scripts that came from another folder wait here, switched off and never run. You read them, and only your click on Approve puts them in your "
          u"config folder. Not now changes nothing.",
          true);
    if (!code_subscription_) {
      code_subscription_ = AddQuarantineChangedCallback(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (!view) return;
            view->code_waiting_requested_ = false;
            if (view->section_ == kPageMods) view->QueueSelect(kPageMods);
          },
          weak_.GetWeakPtr()));
    }
    if (!code_waiting_requested_) {
      code_waiting_requested_ = true;
      ListCodeFromElsewhere(base::BindOnce(
          [](base::WeakPtr<SettingsView> view, config::WaitingVersions waiting) {
            if (!view) return;
            view->code_waiting_ = std::move(waiting);
            view->code_waiting_read_ = true;
            if (view->section_ == kPageMods) view->QueueSelect(kPageMods);
          },
          weak_.GetWeakPtr()));
    }
    if (!code_waiting_read_) {
      Note(card, u"Looking…");
      return;
    }
    if (!code_waiting_.whole && !code_waiting_.note.empty()) Note(card, base::UTF8ToUTF16(code_waiting_.note));
    if (code_waiting_.versions.empty()) Note(card, u"Nothing is waiting.");
    // Every waiting version has its row: the page scrolls.
    for (const config::QuarantinedVersion& version : code_waiting_.versions) {
      const std::optional<config::QuarantineKey> key = config::ParseQuarantineName(version.item);
      if (!key) continue;
      std::string title = std::string(config::CodeKindName(key->kind)) + " " + key->id;
      if (version.origin) title += " · " + config::OriginLine(*version.origin);
      const std::u16string text = base::UTF8ToUTF16(title);
      Action(card, text, u"Review…",
             base::BindRepeating(&SettingsView::ReviewCode, weak_.GetWeakPtr(), key->kind, key->id, version.hash), base::StrCat({u"Review: ", text}));
    }
    if (!code_result_.empty()) Label(card, base::UTF8ToUTF16(code_result_), true);
  }
  void ReviewCode(config::CodeKind kind, std::string id, std::string hash) {
    if (!browser_) return;
    ReviewCodeFromElsewhere(browser_.get(), kind, id, hash, base::BindRepeating([](base::WeakPtr<SettingsView> view) { return !!view; }, weak_.GetWeakPtr()),
                            base::BindOnce(
                                [](base::WeakPtr<SettingsView> view, std::string result) {
                                  if (!view) return;
                                  view->code_result_ = std::move(result);
                                  view->code_waiting_requested_ = false;  // listed again: an approved version leaves the list
                                  if (view->section_ == kPageMods) view->QueueSelect(kPageMods);
                                },
                                weak_.GetWeakPtr()));
  }
  // Settings > Advanced > Changes (docs/plans/v0.2/step-8.md, sections 1 and 2): what changed in the config folder, by day, with an undo. Not in a private or Guest window, and not in a run
  // that records nothing (safe mode among them).
  void ConfigChangesCard() {
    auto* service = ConfigService::Get();
    if (!service || !service->keeps_history() || browser_->GetProfile()->IsGuestSession() || browser_->GetProfile()->IsOffTheRecord()) return;
    if (!changes_subscription_) {
      changes_subscription_ = service->SubscribeToHistory(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (!view) return;
            view->CloseForgottenChanges();
            view->changes_stale_ = true;
            view->FillConfigChanges();
          },
          weak_.GetWeakPtr()));
      changes_forgets_ = service->history_forgets();
    }
    Header(u"Changes");
    auto* card = Card();
    Label(card,
          u"Crescent keeps the older versions of the text files in your config folder, on this computer only, so that a change can be undone. It leaves out files that look like they hold "
          u"a password or a key, but it can only know the usual ones.",
          true);
    changes_list_.SetView(card->AddChildView(std::make_unique<SettingsGroup>(/*filled=*/false)));
    FillConfigChanges();
  }
  // The rows follow the folder while the page is open: only they are made again, so that a change elsewhere on the page keeps its focus.
  void FillConfigChanges() {
    views::View* const card = changes_list_.view();
    auto* service = ConfigService::Get();
    if (!card || !service) return;
    if (changes_stale_ && !service->history_forgetting()) ReadConfigChanges();
    card->RemoveAllChildViews();
    AddConfigChangeRows(card, service);
    card->InvalidateLayout();
    if (body_) body_->InvalidateLayout();
    InvalidateLayout();
  }
  void AddConfigChangeRows(views::View* card, ConfigService* service) {
    const ConfigHistoryState* state = service->history_state();
    if (state && !state->recorded) Note(card, base::UTF8ToUTF16("Changes are not being recorded: " + config::WholeCodeText(state->why)));
    if (const std::string name = service->TakeDamagedHistoryName(); !name.empty()) changes_damaged_ = name;
    if (!changes_damaged_.empty()) {
      Note(card, base::UTF8ToUTF16("The list of changes was damaged, so a new one was begun. The old one is " + changes_damaged_ + " in Crescent’s data folder."));
    }
    if (state && !state->not_forgotten.empty()) Note(card, base::UTF8ToUTF16("Forget history is not finished. Crescent tries again: " + config::WholeCodeText(state->not_forgotten)));
    for (const std::string& name : state ? state->left_alone : std::vector<std::string>()) {
      Note(card, base::UTF8ToUTF16(config::WholeCodeText(name) + " in Crescent’s data folder is named like an old history, but Crescent did not mark it as its own. It stays: remove it yourself if you do not need it."));
    }
    if (state && !state->not_pruned.empty()) Note(card, base::UTF8ToUTF16("Old versions that should be gone are still there: " + config::WholeCodeText(state->not_pruned)));
    if (state && state->names_left_out > 0) {
      Note(card, base::NumberToString16(state->names_left_out) +
                     (state->names_left_out == 1 ? u" file or folder is left out, because its name looks like it holds a password or a key."
                                                 : u" files or folders are left out, because their names look like they hold a password or a key."));
    }
    if (state && state->not_looked_at_count > 0 && !state->not_looked_at.empty()) {
      std::string text = "Not looked at: " + config::PrintableCodeText(state->not_looked_at.front());
      if (state->not_looked_at_count > 1) text += ", and " + base::NumberToString(state->not_looked_at_count - 1) + " more";
      Note(card, base::UTF8ToUTF16(text));
    }
    if (service->history_forgetting()) {
      Note(card, u"Forgetting…");  // no row and no button until it is done, in any window
      return;
    }
    if (!changes_result_.empty()) Note(card, base::UTF8ToUTF16(changes_result_));
    if (!changes_read_) {
      Note(card, u"Looking…");
      return;
    }
    if (!changes_.problem.empty()) Note(card, base::UTF8ToUTF16("The list cannot be read: " + config::WholeCodeText(changes_.problem)));
    if (changes_.rows.empty() && changes_.problem.empty()) Note(card, u"Nothing has changed since Crescent began to keep versions.");
    base::Time day;
    for (const config::HistoryRow& row : changes_.rows) {
      const base::Time time = base::Time::FromTimeT(static_cast<time_t>(row.at));
      if (const base::Time midnight = time.LocalMidnight(); midnight != day) {
        day = midnight;
        Note(card, base::TimeFormatFriendlyDate(time));
      }
      const std::u16string text = base::StrCat({base::TimeFormatTimeOfDay(time), u" · ", base::UTF8ToUTF16(row.files), u" · ", base::UTF8ToUTF16(row.source)});
      Action(card, text, u"Show…", base::BindRepeating(&SettingsView::ShowConfigChange, weak_.GetWeakPtr(), row.n, text), base::StrCat({u"Show change: ", text}));
    }
    if (changes_.more) {
      Action(card, u"There are older changes.", u"Show more", base::BindRepeating(&SettingsView::ShowMoreConfigChanges, weak_.GetWeakPtr()), u"Show more changes");
    }
    Action(card, u"Forget every version kept so far. Your files stay as they are.", u"Forget history…", base::BindRepeating(&SettingsView::ConfirmForgetHistory, weak_.GetWeakPtr()));
  }
  void ReadConfigChanges() {
    auto* service = ConfigService::Get();
    if (!service) return;
    changes_stale_ = false;
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
                                                 base::BindOnce(&ReadConfigHistoryRows, service->history_data_folder(), changes_shown_),
                                                 base::BindOnce(&SettingsView::OnConfigChangesRead, weak_.GetWeakPtr(), ++changes_ask_));
  }
  void OnConfigChangesRead(int ask, ConfigHistoryRows rows) {
    if (ask != changes_ask_) return;  // a later one is on its way
    changes_ = std::move(rows);
    changes_read_ = true;
    FillConfigChanges();
  }
  void ShowMoreConfigChanges() {
    changes_shown_ += kConfigChangesStep;
    ReadConfigChanges();
  }
  // Whether a dialog of this window can open now. One that is being closed by the press that led here is no hindrance.
  bool CanAskAboutChanges() const {
    auto* service = ConfigService::Get();
    return browser_ && GetWidget() && service && !service->history_forgetting() && (!config_dialog_ || config_dialog_->IsClosed());
  }
  void OpenChangesDialog(ui::DialogModel::Builder& builder) {
    config_dialog_ = constrained_window::ShowBrowserModal(builder.Build(), GetWidget()->GetNativeWindow())->GetWeakPtr();
    changes_dialog_ = config_dialog_;
  }
  // "Forget history" was pressed, here or in another window: the rows go, and so does a dialog that shows an older version, or asks to put one back.
  void CloseForgottenChanges() {
    auto* service = ConfigService::Get();
    if (!service || service->history_forgets() == changes_forgets_) return;
    changes_forgets_ = service->history_forgets();
    changes_ = ConfigHistoryRows();
    changes_read_ = false;
    ++changes_ask_;  // a listing that is on its way is of before
    if (changes_dialog_ && !changes_dialog_->IsClosed()) changes_dialog_->Close();
  }
  // Whether what was asked for at `forgets` is of a history that was forgotten since.
  static bool IsForgotten(int forgets) {
    auto* service = ConfigService::Get();
    return !service || service->history_forgets() != forgets;
  }
  void ShowConfigChange(uint64_t n, std::u16string title) {
    auto* service = ConfigService::Get();
    if (!service || !CanAskAboutChanges()) return;
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
                                                 base::BindOnce(&ReadConfigHistoryChange, service->history_data_folder(), n),
                                                 base::BindOnce(&SettingsView::OnConfigChangeRead, weak_.GetWeakPtr(), n, std::move(title), service->history_forgets()));
  }
  void OnConfigChangeRead(uint64_t n, std::u16string title, int forgets, ConfigHistoryChange change) {
    if (IsForgotten(forgets) || !CanAskAboutChanges()) return;
    ui::DialogModel::Builder builder;
    builder.SetTitle(std::move(title));
    if (!change.problem.empty()) {
      builder.AddParagraph(ui::DialogModelLabel(base::UTF8ToUTF16(config::WholeCodeText(change.problem)))).AddOkButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Done"));
      OpenChangesDialog(builder);
      return;
    }
    // Neither button changes anything: each shows first what would be done.
    builder.AddCustomField(std::make_unique<views::BubbleDialogModelHost::CustomView>(ConfigChangesBox(change.files, {}), views::BubbleDialogModelHost::FieldType::kControl),
                           kConfigChangesField)
        .SetInitiallyFocusedField(kConfigChangesField)
        .AddOkButton(base::BindOnce(&SettingsView::PlanConfigUndo, weak_.GetWeakPtr(), n, /*back_to_before=*/false), ui::DialogModel::Button::Params().SetLabel(u"Undo this change…"))
        .AddExtraButton(base::BindRepeating([](base::WeakPtr<SettingsView> view, uint64_t n, const ui::Event&) {
                          if (!view) return;
                          if (view->config_dialog_) view->config_dialog_->Close();
                          view->PlanConfigUndo(n, /*back_to_before=*/true);
                        }, weak_.GetWeakPtr(), n),
                        ui::DialogModel::Button::Params().SetLabel(u"Go back to before this…"))
        .AddCancelButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Done"))
        .OverrideDefaultButton(ui::mojom::DialogButton::kCancel);
    OpenChangesDialog(builder);
  }
  void PlanConfigUndo(uint64_t n, bool back_to_before) {
    auto* service = ConfigService::Get();
    if (!service || service->history_forgetting()) return;
    service->PlanUndo(n, back_to_before, base::BindOnce(&SettingsView::OnConfigUndoPlanned, weak_.GetWeakPtr(), back_to_before, service->history_forgets()));
  }
  // What the undo would do, whole. The plan that is shown goes into the button, and is what is carried out.
  void OnConfigUndoPlanned(bool back_to_before, int forgets, std::unique_ptr<ConfigUndo> undo) {
    if (IsForgotten(forgets) || !CanAskAboutChanges()) return;
    const config::UndoView& view = undo->view;
    ui::DialogModel::Builder builder;
    if (!undo->problem.empty() || view.changes == 0) {
      builder.SetTitle(u"Nothing can be undone")
          .AddParagraph(ui::DialogModelLabel(!undo->problem.empty()  ? base::UTF8ToUTF16(config::WholeCodeText(undo->problem))
                                             : view.plain.empty() ? std::u16string(u"Every file is as it was before.")
                                                                  : std::u16string(u"No file would be changed.")));
      if (!view.plain.empty()) {
        builder.AddCustomField(std::make_unique<views::BubbleDialogModelHost::CustomView>(ConfigChangesBox(view.plain, {}), views::BubbleDialogModelHost::FieldType::kControl),
                               kConfigChangesField);
      }
      builder.AddOkButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Done"));
      OpenChangesDialog(builder);
      return;
    }
    std::u16string text = view.changes == 1 ? std::u16string(u"This changes 1 file.") : base::StrCat({u"This changes ", base::NumberToString16(view.changes), u" files."});
    text += u" What is there now is kept in config-backups, in your config folder. Afterwards Crescent treats the files like any other edit of yours.";
    if (view.marked > 0) text += u" Some of them can run something: they are at the end of the list.";
    auto box = ConfigChangesBox(view.plain, view.running);
    builder.SetTitle(back_to_before ? u"Go back to before this change?" : u"Undo this change?")
        .AddParagraph(ui::DialogModelLabel(text))
        .AddCustomField(std::make_unique<views::BubbleDialogModelHost::CustomView>(std::move(box), views::BubbleDialogModelHost::FieldType::kControl), kConfigChangesField)
        .SetInitiallyFocusedField(kConfigChangesField)
        .AddOkButton(base::BindOnce(&SettingsView::CarryOutConfigUndo, weak_.GetWeakPtr(), std::move(undo)),
                     ui::DialogModel::Button::Params().SetLabel(back_to_before ? u"Go back" : u"Undo"))
        .AddCancelButton(base::DoNothing())
        .OverrideDefaultButton(ui::mojom::DialogButton::kCancel);  // Enter alone changes no file
    OpenChangesDialog(builder);
  }
  void CarryOutConfigUndo(std::unique_ptr<ConfigUndo> undo) {
    if (auto* service = ConfigService::Get()) service->CarryOutUndo(std::move(undo), base::BindOnce(&SettingsView::OnConfigUndone, weak_.GetWeakPtr()));
  }
  void OnConfigUndone(ConfigUndoResult result) {
    const std::u16string summary = base::UTF8ToUTF16(config::WholeCodeText(result.summary));
    GetViewAccessibility().AnnouncePolitely(summary);
    changes_result_ = base::UTF16ToUTF8(summary);
    FillConfigChanges();
    if (!CanAskAboutChanges()) return;
    std::vector<config::HistoryBlock> files;
    for (std::string& line : result.lines) {
      config::HistoryBlock file;
      file.note = std::move(line);
      files.push_back(std::move(file));
    }
    ui::DialogModel::Builder builder;
    builder.SetTitle(summary);
    if (!files.empty()) {
      builder.AddCustomField(std::make_unique<views::BubbleDialogModelHost::CustomView>(ConfigChangesBox(files, {}), views::BubbleDialogModelHost::FieldType::kControl), kConfigChangesField)
          .SetInitiallyFocusedField(kConfigChangesField);
    }
    builder.AddOkButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Done"));
    OpenChangesDialog(builder);
  }
  void ConfirmForgetHistory() {
    if (!CanAskAboutChanges()) return;
    ui::DialogModel::Builder builder;
    builder.SetTitle(u"Forget history?")
        .AddParagraph(ui::DialogModelLabel(u"Crescent removes every older version of your config files that it keeps, and begins again with the files as they are now. Your files, and the copies in "
                                           u"config-backups, stay. A change from before this can no longer be undone here."))
        .AddOkButton(base::BindOnce(&SettingsView::ForgetConfigHistory, weak_.GetWeakPtr()), ui::DialogModel::Button::Params().SetLabel(u"Forget"))
        .AddCancelButton(base::DoNothing())
        .OverrideDefaultButton(ui::mojom::DialogButton::kCancel);
    OpenChangesDialog(builder);
  }
  void ForgetConfigHistory() {
    auto* service = ConfigService::Get();
    if (!service) return;
    changes_dialog_.reset();  // the question that was just answered closes by itself
    service->ForgetHistory(base::BindOnce(
        [](base::WeakPtr<SettingsView> view, std::string why) {
          if (!view) return;
          view->changes_result_ = why.empty() ? "The history was forgotten." : "Not everything could be forgotten: " + config::WholeCodeText(why);
          view->changes_damaged_.clear();
          view->GetViewAccessibility().AnnouncePolitely(base::UTF8ToUTF16(view->changes_result_));
          view->FillConfigChanges();
        },
        weak_.GetWeakPtr()));
  }
  // Settings > Advanced > Scripts (docs/plans/v0.2/cli-and-agents.md, sections 2.6, 2.7 and 2.10): the switch of the control channel, what scripts were allowed and
  // refused, and what they did. Remove and Allow change the grants with the person as the one acting, which no request of the channel is.
  void ScriptsCard() {
    PrefService* local = g_browser_process->local_state();
    if (!local || !local->FindPreference(kControlEnabledPref) || browser_->GetProfile()->IsGuestSession() || browser_->GetProfile()->IsOffTheRecord()) return;
    Header(u"Scripts");
    auto* card = Card();
    Bool(card, u"Let programs talk to this browser", local, kControlEnabledPref);
    Label(card,
          u"The crescent tool and your coding agents can connect while this is on. Only your own user account can. Some requests are answered as they come; for the "
          u"others Crescent asks you first.",
          true);
    auto* service = ControlService::OfBrowser();
    if (!service) return;
    ControlGrants& grants = service->grants();
    if (!scripts_subscription_) {
      scripts_subscription_ = grants.Subscribe(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (!view || view->section_ != kPageAdvanced) return;
            view->script_log_stale_ = true;
            view->QueueSelect(kPageAdvanced);
          },
          weak_.GetWeakPtr()));
    }
    if (const std::string note = grants.FileNote(); !note.empty()) Note(card, base::UTF8ToUTF16(note));

    Header(u"Allowed to scripts");
    auto* allowed = Card();
    const std::vector<control::GrantGate::Held> held_grants = grants.gate().Granted();
    if (held_grants.empty()) Note(allowed, u"Nothing beyond what every script may do.");
    for (const control::GrantGate::Held& held : held_grants) {
      const std::u16string title = base::UTF8ToUTF16(control::CapabilityTitle(held.capability));
      auto* button = Action(allowed, title, u"Remove",
                            base::BindRepeating(&SettingsView::RemoveScriptGrant, weak_.GetWeakPtr(), held.actor, held.capability, held.profile),
                            base::StrCat({u"Remove: ", title}));
      std::u16string lasts = base::StrCat(
          {ScriptActor(held.actor), u" · ", base::UTF8ToUTF16(control::LastsLabel(held.scope, grants.saves())), u", allowed ", ScriptTime(held.since)});
      if (!held.profile.empty()) lasts = base::StrCat({lasts, u" · Profile ", base::UTF8ToUTF16(held.profile)});
      Label(button->parent(), lasts, true);
    }

    Header(u"Asked and refused");
    auto* asked = Card();
    const std::vector<control::GrantGate::Refusal>& refused = grants.gate().refused();
    Note(asked, refused.empty()   ? u"Nothing since Crescent started."
                : grants.saves() ? u"Allow lets every script do it from now on, until you remove it."
                                 : u"Allow lets every script do it until you quit or remove it.");
    for (auto it = refused.rbegin(); it != refused.rend(); ++it) {
      const std::u16string title = base::UTF8ToUTF16(control::CapabilityTitle(it->capability));
      auto* button = Action(asked, title, u"Allow",
                            base::BindRepeating(&SettingsView::AllowScriptRefusal, weak_.GetWeakPtr(), it->actor, it->capability, it->profile),
                            base::StrCat({u"Allow: ", title}));
      Label(button->parent(), base::StrCat({ScriptActor(it->actor), u" · Refused ", ScriptTime(it->at)}), true);
    }

    Header(u"Recent script activity");
    auto* recent = Card();
    if (script_log_stale_) ReadScriptLog();
    if (!script_stopped_.empty()) Note(recent, script_stopped_);
    if (script_log_.empty()) Note(recent, script_log_read_ ? u"No script has asked for anything." : u"Reading…");
    constexpr size_t kRunsShown = 10;
    constexpr size_t kLinesShown = 8;
    for (size_t i = 0; i < std::min(script_log_.size(), kRunsShown); ++i) {
      const control::LogGroup& run = script_log_[i];
      // Who asked is said on each line: a cause is the client's own word, so one group may hold two programs.
      auto* row = Row(recent, base::UTF8ToUTF16(control::LogGroupTitle(run)));
      for (size_t j = 0; j < std::min(run.rows.size(), kLinesShown); ++j) {
        const control::LogRow& line = run.rows[j];
        std::u16string text = base::StrCat({ScriptTime(line.at), u"  ", base::UTF8ToUTF16(line.verb)});
        if (!line.command.empty()) text = base::StrCat({text, u" ", base::UTF8ToUTF16(line.command)});
        text = base::StrCat({text, u": ", base::UTF8ToUTF16(control::LogRowOutcome(line)), u" · ", base::UTF8ToUTF16(control::LogRowCaller(line))});
        row->AddSubtitle(text);
      }
      if (run.rows.size() > kLinesShown) row->AddSubtitle(base::StrCat({u"and ", base::NumberToString16(run.rows.size() - kLinesShown), u" more"}));
      // Only while there is something to stop: most runs are over when the person looks.
      const control::ScriptRun script = control::RunOf(run);
      if (!service->HasScript(script)) continue;
      auto* stop = row->AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&SettingsView::StopScript, weak_.GetWeakPtr(), script), u"Stop this script"));
      StyleButton(stop);
      stop->SetTooltipText(u"Closes the connections and sessions of this run. One that another run used too is closed for both.");
      stop->GetViewAccessibility().SetName(base::StrCat({u"Stop this script: ", base::UTF8ToUTF16(control::LogGroupTitle(run))}));
    }
    Action(recent, u"The newest run first.", u"Refresh", base::BindRepeating(&SettingsView::RefreshScriptLog, weak_.GetWeakPtr()), u"Refresh script activity");
  }
  // The grants name a script by its actor; "script:cli" is every program that uses the channel.
  static std::u16string ScriptActor(const std::string& actor) { return actor == "script:cli" ? std::u16string(u"Every script") : base::UTF8ToUTF16(actor); }
  // A time the channel wrote (UTC, ISO 8601), in the person's own words; as it is when it cannot be read.
  static std::u16string ScriptTime(const std::string& at) {
    base::Time time;
    return base::Time::FromString(at.c_str(), &time) ? base::TimeFormatShortDateAndTime(time) : base::UTF8ToUTF16(at);
  }
  void ReadScriptLog() {
    script_log_stale_ = false;
    auto* service = ControlService::OfBrowser();
    if (!service) return;
    service->ReadRecentLog(base::BindOnce(
        [](base::WeakPtr<SettingsView> view, std::vector<std::string> lines) {
          if (!view) return;
          view->script_log_ = control::GroupLog(lines);
          view->script_log_read_ = true;
          if (view->section_ == kPageAdvanced) view->QueueSelect(kPageAdvanced);
        },
        weak_.GetWeakPtr()));
  }
  // Closes the connections of one run of the log, ends its page sessions and takes back what it was allowed once or for them (ControlService::StopScript).
  void StopScript(const control::ScriptRun& script) {
    auto* service = ControlService::OfBrowser();
    if (!service) return;
    script_stopped_ = base::UTF8ToUTF16(service->StopScript(script));
    GetViewAccessibility().AnnouncePolitely(script_stopped_);
    script_log_stale_ = true;  // it has the lines of what was stopped
    QueueSelect(kPageAdvanced);
  }
  void RefreshScriptLog() {
    script_stopped_.clear();
    script_log_stale_ = true;
    QueueSelect(kPageAdvanced);
  }
  void RemoveScriptGrant(const std::string& actor, const std::string& capability, const std::string& profile) {
    if (auto* service = ControlService::OfBrowser()) service->grants().Remove({command::ActorType::kUser, "settings"}, actor, capability, profile);
  }
  void AllowScriptRefusal(const std::string& actor, const std::string& capability, const std::string& profile) {
    if (auto* service = ControlService::OfBrowser()) service->grants().AllowRefused({command::ActorType::kUser, "settings"}, actor, capability, profile);
  }
#endif
  // Settings > Advanced: "Run my programs" (docs/plans/v0.2/files-and-rules.md 0.5), the one switch for the programs that commands, command-bar providers, Live Folders, widgets and pages
  // name (crescent/script_runner.h). It is this computer's own, kept in Local State and never in a file, so that only a person in Crescent's own window can turn it on.
  // Hooks are not under it.
  void ProgramsCard() {
    PrefService* local = g_browser_process->local_state();
    if (!local || !local->FindPreference(kProgramsAllowedPref) || browser_->GetProfile()->IsGuestSession()) return;
    Header(u"Programs");
    auto* card = Card();
    Bool(card, u"Run my programs", local, kProgramsAllowedPref);
    Label(card,
          u"Lets commands, command-bar providers, Live Folders, sidebar widgets and your own pages in your config folder start programs you wrote or chose. A program starts only if you or root own it "
          u"and nobody else can change it or the file that names it, it is named in full (nothing is looked up on PATH), and it stops when its time is up. A "
          u"script starts with #!; a compiled program does not need to. At most 64 Live Folder runs wait for their turn. Hooks are not affected.",
          true);
#if BUILDFLAG(IS_WIN)
    Label(card, u"Programs run on macOS and Linux for now.", true);
#endif
  }
  // Settings > Advanced > Secrets (v0.2 step 5): the names that are set and those the config files ask for, with where each is used, and the only place that sets, replaces
  // or removes one. A value is typed into a password field, goes to the service (crescent/secrets_service.h), and is never shown again.
  void SecretsCard() {
    if (browser_->GetProfile()->IsGuestSession() || browser_->GetProfile()->IsOffTheRecord()) return;
    Header(u"Secrets");
    auto* card = Card();
#if BUILDFLAG(IS_WIN)
    Note(card, u"Secrets are not on this system yet.");
#else
    SecretsService& service = SecretsService::Get();
    if (!secrets_subscription_) {
      secrets_subscription_ = service.OnChanged(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view, const std::string&) {
            if (view) view->ListSecrets(false);
          },
          weak_.GetWeakPtr()));
      const base::RepeatingClosure files_changed = base::BindRepeating(&SettingsView::SecretUsesChanged, weak_.GetWeakPtr());
      if (auto* config = ConfigService::Get()) secrets_config_subscription_ = config->Subscribe(files_changed);
      if (auto* pages = PagesServiceFor(browser_->GetProfile())) secrets_pages_subscription_ = pages->Subscribe(files_changed);
      ListSecrets(false);
    }
    Action(card, u"Passwords and keys for your own files", u"Add…", base::BindRepeating(&SettingsView::AskSecret, weak_.GetWeakPtr(), std::string(), false), u"Add a secret…");
    Label(card,
          u"Your config files hold only a secret’s name. A page’s calendar address and the programs you start get its value. It is kept on this computer, sealed with a key "
          u"from the system’s keychain, and is not shown again after you save it.",
          true);
    if (!secrets_result_.empty()) Note(card, secrets_result_);
    if (!secrets_listing_) {
      Note(card, u"Looking…");
      return;
    }
    if (secrets_listing_->state != SecretsState::kOk) {
      Action(card, base::UTF8ToUTF16(SecretsStateText(secrets_listing_->state)), u"Try again", base::BindRepeating(&SettingsView::ListSecrets, weak_.GetWeakPtr(), true),
             u"Try to read the secrets again");
    }
    const bool safe_mode = SafeModeNow().on;
    secret_uses_ = SecretUses();
    for (const config::SecretRow& secret : config::SecretRows(secrets_listing_->names, secret_uses_)) {
      const std::u16string name = base::UTF8ToUTF16(secret.name);
      auto* row = Row(card, name);
      const std::u16string used = safe_mode ? std::u16string(u"Safe mode is on: your config files are not read") : base::UTF8ToUTF16(config::SecretUsedByText(secret));
      row->AddSubtitle(secret.set ? used : base::StrCat({u"Not set. ", used}));
      auto button = [&](const std::u16string& text, const std::u16string& accessible_name, base::RepeatingClosure action) {
        auto* added = row->AddChildView(std::make_unique<views::LabelButton>(std::move(action), text));
        StyleButton(added);
        added->GetViewAccessibility().SetName(accessible_name);
      };
      if (!secret.set) {
        button(u"Add…", base::StrCat({u"Add ", name, u"…"}), base::BindRepeating(&SettingsView::AskSecret, weak_.GetWeakPtr(), secret.name, false));
        continue;
      }
      button(u"Replace…", base::StrCat({u"Replace ", name, u"…"}), base::BindRepeating(&SettingsView::AskSecret, weak_.GetWeakPtr(), secret.name, true));
      button(u"Remove…", base::StrCat({u"Remove ", name, u"…"}), base::BindRepeating(&SettingsView::AskSecretRemoval, weak_.GetWeakPtr(), secret.name));
    }
#endif
  }
#if !BUILDFLAG(IS_WIN)
  // What the config files, and the pages of this Profile, name.
  std::vector<config::SecretUse> SecretUses() const {
    std::vector<config::SecretUse> uses;
    if (const ConfigService* config = ConfigService::Get()) {
      if (const auto* commands = config->commands_resolved()) config::AddCommandSecretUses(*commands, &uses);
      if (const auto* folders = config->live_folders_resolved()) config::AddLiveFolderSecretUses(*folders, &uses);
      if (const auto* layout = config->layout_resolved()) config::AddLayoutSecretUses(*layout, &uses);
    }
    if (const PagesService* pages = PagesServiceFor(browser_->GetProfile())) {
      for (const LoadedPage& page : pages->snapshot().pages) {
        if (page.loaded) config::AddPageSecretUses(page.file, &uses);
      }
    }
    return uses;
  }
  // Both services tell of much that is not a name: the page is drawn again only for one.
  void SecretUsesChanged() {
    if (browser_ && section_ == kPageAdvanced && SecretUses() != secret_uses_) QueueSelect(kPageAdvanced);
  }
  // `again`: the person pressed Try again, so the system may ask them for the key.
  void ListSecrets(bool again) {
    const int ask = ++secrets_ask_;
    SecretsService::Get().List(again, base::BindOnce(
        [](base::WeakPtr<SettingsView> view, int asked, SecretsListing listing) {
          if (!view || view->secrets_ask_ != asked) return;
          view->secrets_listing_ = listing;
          view->QueueSelect(kPageAdvanced);
        },
        weak_.GetWeakPtr(), ask));
  }
  // The revision of a secret as the page shows it. What the person confirms is for that one: if it was changed since, nothing is done.
  std::string SecretRevision(const std::string& name) const {
    if (!secrets_listing_) return std::string();
    const auto found = secrets_listing_->revisions.find(name);
    return found == secrets_listing_->revisions.end() ? std::string() : found->second;
  }
  // Add… with an empty `name`, or for a name a file asks for; Replace… for one that is set.
  void AskSecret(const std::string& name, bool replace) {
    if (!browser_ || !GetWidget() || (secret_dialog_ && !secret_dialog_->IsClosed())) return;
    auto delegate = std::make_unique<SecretDelegate>(name, secrets_listing_ ? secrets_listing_->names : std::vector<std::string>(),
                                                     base::BindRepeating(&SettingsView::SaveSecret, weak_.GetWeakPtr(), replace ? std::optional<std::string>(SecretRevision(name)) : std::nullopt));
    auto* ptr = delegate.get();
    ui::DialogModel::Builder builder(std::move(delegate));
    builder.SetTitle(name.empty() ? std::u16string(u"Add a secret") : base::StrCat({replace ? u"Replace " : u"Add ", base::UTF8ToUTF16(name)}));
    if (name.empty()) {
      builder.AddTextfield(kSecretNameField, u"Name", std::u16string(), ui::DialogModelTextfield::Params().SetAccessibleName(u"Name of the secret"));
      builder.AddParagraph(ui::DialogModelLabel(u"Use capital letters, digits and _, at most 64, and don’t start with a digit."), std::u16string(), kSecretNameError);
      builder.AddParagraph(ui::DialogModelLabel(u"There is a secret with this name. Use Replace… to change it."), std::u16string(), kSecretTakenError);
    }
    views::Textfield* field = nullptr;
    std::unique_ptr<views::View> row = MakeSecretField(u"Value", u"Value of the secret", &field);
    ptr->SetValueField(field);
    builder.AddCustomField(std::make_unique<views::BubbleDialogModelHost::CustomView>(std::move(row), views::BubbleDialogModelHost::FieldType::kControl, field), kSecretValueField);
    builder.AddParagraph(ui::DialogModelLabel(u"Enter a value on one line, of at most 4096 bytes."), std::u16string(), kSecretValueError);
    builder.AddOkButton(base::BindRepeating(&SecretDelegate::Accept, base::Unretained(ptr)), ui::DialogModel::Button::Params().SetLabel(u"Save"));
    builder.AddCancelButton(base::DoNothing());
    if (name.empty()) {
      builder.SetInitiallyFocusedField(kSecretNameField);
    } else {
      builder.SetInitiallyFocusedField(kSecretValueField);
    }
    auto model = builder.Build();
    if (name.empty()) {
      model->SetVisible(kSecretNameError, false);
      model->SetVisible(kSecretTakenError, false);
    }
    model->SetVisible(kSecretValueError, false);
    secret_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  void AskSecretRemoval(const std::string& name) {
    if (!browser_ || !GetWidget() || (secret_dialog_ && !secret_dialog_->IsClosed())) return;
    auto model = ui::DialogModel::Builder().SetTitle(base::StrCat({u"Remove ", base::UTF8ToUTF16(name), u"?"}))
        .AddParagraph(ui::DialogModelLabel(u"What uses it stops working until you add it again. Crescent can’t show you its value first."))
        .AddOkButton(base::BindOnce(&SettingsView::RemoveSecret, weak_.GetWeakPtr(), name, SecretRevision(name)), ui::DialogModel::Button::Params().SetLabel(u"Remove"))
        .AddCancelButton(base::DoNothing()).Build();
    secret_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  // `revision`: none for Add….
  void SaveSecret(std::optional<std::string> revision, const std::string& name, std::string value) {
    auto saved = base::BindOnce(&SettingsView::SecretWritten, weak_.GetWeakPtr(), base::StrCat({name, " was saved."}));
    if (revision) {
      SecretsService::Get().Replace(name, std::move(value), *revision, std::move(saved));
    } else {
      SecretsService::Get().Add(name, std::move(value), std::move(saved));
    }
  }
  void RemoveSecret(const std::string& name, const std::string& revision) {
    SecretsService::Get().Remove(name, revision, base::BindOnce(&SettingsView::SecretWritten, weak_.GetWeakPtr(), base::StrCat({name, " was removed."})));
  }
  void SecretWritten(const std::string& done, SecretWrite result) {
    secrets_result_ = base::UTF8ToUTF16(result == SecretWrite::kDone ? done : SecretWriteText(result));
    GetViewAccessibility().AnnouncePolitely(secrets_result_);
    ListSecrets(false);
  }
#endif
  // Settings > Advanced > Mode: which mode of modes/ is on. Not there while the folder has none. The page is drawn again when a mode goes on or off.
  void ModeCard() {
    const ConfigService* service = ConfigService::Get();
    if (!service || service->modes().empty() || browser_->GetProfile()->IsGuestSession()) return;
    Header(u"Mode");
    auto* card = Card();
    std::vector<std::u16string> items = {u"Off"};
    std::vector<std::string> ids = {std::string()};
    std::optional<size_t> selected = 0;
    for (const config::Mode& mode : service->modes()) {
      if (mode.id == service->active_mode_id()) selected = ids.size();
      ids.push_back(mode.id);
      items.push_back(base::UTF8ToUTF16(mode.title));
    }
    PopupValue* popup = Popup(Row(card, u"Mode"), u"Mode", std::move(items), selected, base::BindRepeating(
        [](std::vector<std::string> modes, size_t index) {
          if (ConfigService* config = ConfigService::Get(); config && index < modes.size()) config->SetActiveMode(modes[index]);
        }, std::move(ids)));
    popup->SetID(kModeSettingViewId);
    Label(card,
          u"A mode from your config folder’s modes/ lays its settings, link rules and sidebar widgets over yours while it is on. Turning it off gives yours back. A mode "
          u"cannot set blocking, the colour mode or the Little Crescent shortcut.",
          true);
  }
  // The crash note (crescent/crash_note.h), for whoever closed the bubble that offers it. It is about the app, so the row is the same in every window and in safe mode.
  void CrashNoteCard() {
    Header(u"If Crescent stops");
    auto* card = Card();
    Action(card, u"What Crescent knows about the last stop, as text. It is sent to nobody.", u"Crash note…", base::BindRepeating(&SettingsView::ShowCrashNote, weak_.GetWeakPtr()));
  }
  void ShowCrashNote() {
    if (browser_ && GetWidget()) crescent::OpenCrashNoteOver(browser_, GetWidget()->GetWeakPtr());
  }
  // Settings > Advanced: the config folder (crescent/config_service.h): where Crescent's plain-text settings files live, a button that opens it, what state
  // they are in, and for each file with a shipped example a row with "Copy example" or "Reset…". The lines and rows follow the files while this page is open:
  // only their text changes, in place, and only when the text is different.
  void ConfigFolderCard() {
    Header(u"Config folder");
    auto* card = Card();
    auto* service = crescent::ConfigService::Get();
    if (!service) {
      Label(card, u"Config files are not available in this window.", true);
      return;
    }
    if (!config_subscription_) {
      config_subscription_ = service->Subscribe(base::BindRepeating(&SettingsView::RefreshConfigStatus, base::Unretained(this)));
    }
    const base::FilePath& folder = service->config_folder();
    const crescent::SafeModeSession& safe = crescent::SafeModeNow();
    if (safe.on) {
      Label(card, safe.revealed_folder.empty() ? u"Safe mode" : base::UTF8ToUTF16(safe.revealed_folder.AsUTF8Unsafe()), true);
    } else {
      Label(card, folder.empty() ? u"No config folder is available on this computer." : base::UTF8ToUTF16(folder.AsUTF8Unsafe()), true);
    }
    auto* open = Action(card, u"Plain-text files for your own settings. Updates keep your changes.", u"Open config folder",
                        base::BindRepeating(&SettingsView::OpenConfigFolder, weak_.GetWeakPtr()));
    open->SetEnabled(!folder.empty() || !safe.revealed_folder.empty());  // nothing to open when no folder could be chosen; the line below says why
    for (size_t i = 0; i < config::kExampleFileCount; ++i) {
      auto* button = Action(card, u"", u"", base::BindRepeating(&SettingsView::ExampleFileAction, weak_.GetWeakPtr(), std::string(config::kExampleFiles[i])));
      config_file_buttons_[i].SetView(button);
      config_file_rows_[i].SetView(button->parent());
    }
    // The lines under the rows, in one row of their own (a line comes and goes in place, so it is not a subtitle of a row that may be hidden).
    auto* status = Item(card);
    auto* lines = status->AddChildView(std::make_unique<views::View>());
    lines->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 4));
    status->layout()->SetFlexForView(lines, 1);
    auto line = [&](const std::u16string& text) {
      auto* label = lines->AddChildView(std::make_unique<views::Label>(text));
      StyleLabel(label, kMuted, -2);
      return label;
    };
    // What the last "Copy example" or "Reset…" said, while it is still so.
    auto* note = line(base::UTF8ToUTF16(config_note_.text()));
    note->SetVisible(!config_note_.text().empty());
    config_note_label_.SetView(note);
    RefreshExampleRows();
    RefreshExampleNote();
    // A new version's migration that was skipped or failed at this start.
    if (const std::string migration = config::MigrationStatusLine(service->migrations()); !migration.empty()) line(base::UTF8ToUTF16(migration));
    config_status_text_ = ConfigStatusText();
    config_status_label_.SetView(line(config_status_text_));
    // A hook that failed or is skipped, in the same style; not shown when there is nothing to say.
    config_hooks_text_ = ConfigHooksText();
    auto* hooks = line(config_hooks_text_);
    hooks->SetVisible(!config_hooks_text_.empty());
    config_hooks_label_.SetView(hooks);
  }
  void RefreshExampleRows() {
    auto* service = crescent::ConfigService::Get();
    for (size_t i = 0; i < config::kExampleFileCount; ++i) {
      auto* row = config_file_rows_[i].view();
      auto* button = static_cast<views::LabelButton*>(config_file_buttons_[i].view());
      if (!row || !button) continue;
      const std::u16string file = base::UTF8ToUTF16(config::kExampleFiles[i]);
      const config::FileStatus* status = service && !service->config_folder().empty() ? service->status(config::kExampleFiles[i]) : nullptr;
      row->SetVisible(status != nullptr);  // nothing to say before the first load, or without a folder
      if (!status) continue;
      const config::ExampleRow state = config::ExampleRowFor(*status, service->folder_linked());
      auto* label = views::AsViewClass<SettingsRow>(row)->title();
      label->SetText(file + u" · " + base::UTF8ToUTF16(config::ExampleRowText(state)));
      const bool copy = state == config::ExampleRow::kNotCreated;
      const bool offered = copy || state == config::ExampleRow::kSetInFile;
      button->SetVisible(offered);
      if (!offered) continue;
      button->SetEnabled(!config_request_pending_);
      button->SetText(copy ? u"Copy example" : u"Reset…");
      button->GetViewAccessibility().SetName(copy ? u"Copy example of " + file : u"Reset " + file + u"…");
    }
    InvalidateLayout();
  }
  // The line under the rows: gone once its file is no longer as it was when the line was written.
  void RefreshExampleNote() {
    if (auto* service = crescent::ConfigService::Get(); service && !config_note_.file().empty()) {
      const std::string file = config_note_.file();
      config_note_.Look(service->status(file), service->folder_linked(), service->merged(file));
    }
    auto* label = static_cast<views::Label*>(config_note_label_.view());
    if (!label) return;
    const std::u16string text = base::UTF8ToUTF16(config_note_.text());
    if (label->GetText() == text && label->GetVisible() == !text.empty()) return;
    label->SetText(text);
    label->SetVisible(!text.empty());
    InvalidateLayout();
  }
  void ExampleFileAction(const std::string& file) {
    auto* service = crescent::ConfigService::Get();
    const config::FileStatus* status = service ? service->status(file) : nullptr;
    if (!status || config_request_pending_) return;
    config_note_.Clear();
    RefreshExampleNote();
    switch (config::ExampleRowFor(*status, service->folder_linked())) {
      case config::ExampleRow::kNotCreated:
        SetExampleRequestPending(true);
        service->CopyExample(file, base::BindOnce(&SettingsView::ShowExampleResult, weak_.GetWeakPtr(), file));
        break;
      case config::ExampleRow::kSetInFile:
        ConfirmReset(file);
        break;
      default:
        break;
    }
  }
  // While one request is on its way no row's button answers: the dialog a second one opens would take the place of what the first has to show.
  void SetExampleRequestPending(bool pending) {
    config_request_pending_ = pending;
    RefreshExampleRows();
  }
  void ResetExampleFile(const std::string& file) {
    auto* service = crescent::ConfigService::Get();
    if (!service || config_request_pending_) return;
    SetExampleRequestPending(true);
    service->ResetFile(file, base::BindOnce(&SettingsView::ShowExampleResult, weak_.GetWeakPtr(), file));
  }
  void ConfirmReset(const std::string& file) {
    if (!browser_ || !GetWidget() || (config_dialog_ && !config_dialog_->IsClosed())) return;
    const std::u16string name = base::UTF8ToUTF16(file);
    auto model = ui::DialogModel::Builder().SetTitle(u"Reset " + name + u"?")
        .AddParagraph(ui::DialogModelLabel(u"Your current " + name + u" is kept as a backup in the config folder first. Then Crescent’s example takes its place."))
        .AddOkButton(base::BindOnce(&SettingsView::ResetExampleFile, weak_.GetWeakPtr(), file), ui::DialogModel::Button::Params().SetLabel(u"Reset"))
        .AddCancelButton(base::DoNothing()).Build();
    config_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  void ShowExampleResult(const std::string& file, crescent::ConfigExampleResult result) {
    SetExampleRequestPending(false);
    auto* service = crescent::ConfigService::Get();  // it has read the file again before answering
    config_note_.Set(file, result.message, service ? service->status(file) : nullptr, service && service->folder_linked(),
                     service ? service->merged(file) : nullptr);
    RefreshExampleNote();
    GetViewAccessibility().AnnouncePolitely(base::UTF8ToUTF16(result.message));
    if (!result.diff.text.empty()) ShowResetChanges(file, result);
  }
  // What a reset changed.
  void ShowResetChanges(const std::string& file, const crescent::ConfigExampleResult& result) {
    if (!browser_ || !GetWidget() || (config_dialog_ && !config_dialog_->IsClosed())) return;
    auto model = ui::DialogModel::Builder().SetTitle(base::UTF8ToUTF16(file) + u" was reset")
        .AddParagraph(ui::DialogModelLabel(base::UTF8ToUTF16(config::DiffSummary(result.diff) + ". Your old file is " + result.backup + ", in the config folder.")))
        .AddCustomField(std::make_unique<views::BubbleDialogModelHost::CustomView>(DiffBox(base::UTF8ToUTF16(result.diff.text)),
                                                                                    views::BubbleDialogModelHost::FieldType::kControl),
                        kResetChangesField)
        // The box takes the focus, so it opens at the top of the diff (a selectable line inside it would scroll itself into view).
        .SetInitiallyFocusedField(kResetChangesField)
        .AddOkButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Done"))
        .Build();
    config_dialog_ = constrained_window::ShowBrowserModal(std::move(model), GetWidget()->GetNativeWindow())->GetWeakPtr();
  }
  // The theme templates' files that were changed by something else (crescent/themed_service.h): each is asked about here, with Replace and Leave. Nothing is shown
  // while there is nothing to ask. The page is drawn again when the questions change (RefreshConfigStatus).
  struct ThemedAsk {
    std::string name;
    std::string path;      // the resolved path: what the answer is about, and what is shown
    unsigned long long device = 0;
    unsigned long long inode = 0;
    std::string seen;
  };
  std::vector<ThemedAsk> ThemedAsks() const {
    std::vector<ThemedAsk> asks;
    auto* service = crescent::ConfigService::Get();
    if (!service || !service->themed_status()) return asks;
    for (const auto& target : service->themed_status()->targets) {
      if (target.state != crescent::config::ThemedState::kLeft || target.reason != crescent::config::ThemedReason::kTargetChanged || !target.asking ||
          target.seen.empty() || target.resolved.empty()) {
        continue;
      }
      asks.push_back({target.name, target.resolved, target.seen_device, target.seen_inode, target.seen});
    }
    return asks;
  }
  static std::string ThemedAskKey(const std::vector<ThemedAsk>& asks) {
    std::string key;
    for (const ThemedAsk& ask : asks) key += ask.name + '\n' + ask.path + '\n' + base::NumberToString(ask.device) + ':' + base::NumberToString(ask.inode) + '\n' + ask.seen + '\n';
    return key;
  }
  void ThemedFilesCard() {
    auto* service = crescent::ConfigService::Get();
    if (service && !config_subscription_) {
      config_subscription_ = service->Subscribe(base::BindRepeating(&SettingsView::RefreshConfigStatus, base::Unretained(this)));
    }
    const std::vector<ThemedAsk> asks = ThemedAsks();
    themed_asks_key_ = ThemedAskKey(asks);
    if (asks.empty()) return;
    Header(u"Theme files");
    auto* card = Card();
    for (const ThemedAsk& ask : asks) {
      const std::u16string path = base::UTF8ToUTF16(ask.path);
      Label(card, path + u" was changed by something else", false);
      Action(card, u"Replace writes the theme file over it and keeps the old one next to it, as a .crescent-bak file.", u"Replace",
             base::BindRepeating(&SettingsView::AnswerThemed, weak_.GetWeakPtr(), crescent::ThemedAnswer(ask.name, ask.path, ask.device, ask.inode, ask.seen),
                                  crescent::ThemedChoice::kReplace), u"Replace " + path);
      Action(card, u"Leave keeps the file as it is, and Crescent does not ask again until the file changes.", u"Leave",
             base::BindRepeating(&SettingsView::AnswerThemed, weak_.GetWeakPtr(), crescent::ThemedAnswer(ask.name, ask.path, ask.device, ask.inode, ask.seen),
                                  crescent::ThemedChoice::kLeave), u"Leave " + path);
    }
  }
  // The answer is about the file the question showed: its name, resolved path, identity and bytes. The pass uses it only if all of them are still so.
  void AnswerThemed(crescent::ThemedAnswer answer, crescent::ThemedChoice choice) {
    if (auto* themed = crescent::ThemedService::Get()) themed->Answer(std::move(answer), choice);
  }
  // The hooks line, and after it (the same line, the same rule: only when something is wrong) the theme templates' (config::ThemedStatusLine) and why the last
  // download a rule was to open was not opened (crescent/download_rules.h; as it was when the page was drawn or a config file last changed).
  std::u16string ConfigHooksText() const {
    auto* service = crescent::ConfigService::Get();
    if (!service) return std::u16string();
    std::string text = crescent::config::HooksStatusLine(service->hooks_status());
    if (const auto& themed = service->themed_status()) {
      if (const std::string line = crescent::config::ThemedStatusLine(*themed); !line.empty()) text += (text.empty() ? "" : "  ·  ") + line;
    }
    if (const std::string line = crescent::DownloadOpenStatusLine(); !line.empty()) text += (text.empty() ? "" : "  ·  ") + line;
    return base::UTF8ToUTF16(text);
  }
  // What the status line under the card says now: why there is no folder, what is being done, or how the files are.
  std::u16string ConfigStatusText() const {
    auto* service = crescent::ConfigService::Get();
    if (!service) return u"Config files are not available in this window.";
    if (crescent::SafeModeNow().on) return base::UTF8ToUTF16(crescent::SafeModeNow().sentence);
    if (!config_folder_status_.empty()) return config_folder_status_;
    if (service->config_folder().empty()) {
      return base::UTF8ToUTF16(crescent::config::NoFolderStatusLine(service->folder_error(), service->themes()));
    }
    if (!service->loaded()) return u"Reading config files…";
    return base::UTF8ToUTF16(service->status_line().text);
  }
  // The service says something changed (or Open config folder failed): the label is changed in place when its text is different, and nothing else is rebuilt.
  void RefreshConfigStatus() {
    // A question about a theme file came or went: the Appearance page is drawn again.
    if (section_ == kPageAppearance) {
      if (ThemedAskKey(ThemedAsks()) != themed_asks_key_) QueueSelect(kPageAppearance);
      return;
    }
    if (section_ == kPageAdvanced) {
      RefreshExampleRows();
      RefreshExampleNote();
    }
    if (auto* hooks = static_cast<views::Label*>(config_hooks_label_.view()); hooks && section_ == kPageAdvanced) {
      if (std::u16string text = ConfigHooksText(); text != config_hooks_text_) {
        config_hooks_text_ = std::move(text);
        hooks->SetText(config_hooks_text_);
        hooks->SetVisible(!config_hooks_text_.empty());
        InvalidateLayout();
      }
    }
    auto* label = static_cast<views::Label*>(config_status_label_.view());
    if (!label || section_ != kPageAdvanced) return;
    std::u16string text = ConfigStatusText();
    if (text == config_status_text_) return;
    config_status_text_ = std::move(text);
    label->SetText(config_status_text_);
  }
  void OpenConfigFolder() {
    auto* service = crescent::ConfigService::Get();
    if (!service || !browser_) return;
    // Safe mode did not read the folder, and shows it without making it (RevealSkippedConfigFolder says so when it is not there).
    if (crescent::SafeModeNow().on) {
      crescent::RevealSkippedConfigFolder(browser_.get());
      return;
    }
    if (service->config_folder().empty()) return;
    service->EnsureFolderExists(base::BindOnce(
        [](base::WeakPtr<SettingsView> view, base::FilePath folder, bool exists) {
          if (!view) return;
          view->config_folder_status_ = exists ? std::u16string() : u"The config folder could not be created.";
          if (exists && view->browser_) platform_util::OpenItem(view->browser_->GetProfile(), folder, platform_util::OPEN_FOLDER, base::DoNothing());
          view->RefreshConfigStatus();
        },
        weak_.GetWeakPtr(), service->config_folder()));
  }
  // Settings > Account: Crescent Cloud sign-in. An account is optional and only
  // for Crescent Cloud (crescent/cloud_account.h).
  void CloudAccountCard() {
    Header(u"Crescent Browser account");
    auto* card = Card();
    if (!phone_sync::kPhoneSyncAvailable) {  // only Windows today: there is nothing to sign in for
      Label(card, u"Accounts and sync aren’t on Windows yet. Your Spaces, folders and pins stay on this computer.", true);
      return;
    }
    auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile());
    if (!account) {
      Label(card, u"Crescent Cloud sign-in isn’t available in private and Guest windows.", true);
      return;
    }
    if (!cloud_subscription_) {
      cloud_subscription_ = account->Subscribe(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
          },
          weak_.GetWeakPtr()));
      account->Refresh();
    }
    const cloud::AccountView state = account->View();
    using Kind = cloud::AccountView::Kind;
    switch (state.kind) {
      case Kind::kLoading:
        Label(card, u"Checking…", true);
        break;
      case Kind::kSignedOut:
#if BUILDFLAG(IS_MAC)
        if (const auto line = crescent::mac_sync::MacSync::Get()->AccountLineFor(browser_->GetProfile()); line != crescent::mac_sync::ProfileAccountLine::kOwn) {
          // A Profile that syncs through the account signed in on another Profile of this Mac (one "Add" or "Add Profile…" made): it is not signed in itself, and offering a sign-in here would be a
          // second account's, which the sync refuses. Both Macs say the same thing about it (a Hub Mac hosts every Profile; a joined Mac keeps the linked ones in step with its Hub).
          auto* main = SyncAccount();
          if (main && main != account) {
            const cloud::AccountView main_view = main->View();
            if (main_view.kind == Kind::kSignedIn) Label(card, main_view.name.empty() ? main_view.email : main_view.name + u" · " + main_view.email, false);
          }
          if (line == crescent::mac_sync::ProfileAccountLine::kNotSynced) {
            Label(card, DesktopSyncJoin::Get()->view().hosted
                            ? u"This Profile uses the account signed in on this Mac, but its Spaces, folders and pins are not kept in step with Crescent Cloud."
                            : u"This Profile uses the account signed in on this Mac, but its Spaces, folders and pins are not kept in step with your Hub.", true);
          } else if (main && main->IsOnboardingHost()) {
            Label(card, u"This Profile’s Spaces, folders and pins are kept in step with your phones and Macs through the account signed in on this Mac. Cookies and site data never sync.", true);
          } else {
            Label(card, DesktopSyncJoin::Get()->view().hosted
                            ? u"This Profile’s Spaces, folders and pins are kept in step with Crescent Cloud through the account signed in on this Mac. Cookies and site data never sync."
                            : u"This Profile’s Spaces, folders and pins are kept in step with your Hub through the account signed in on this Mac. Cookies and site data never sync.", true);
          }
          break;
        }
#endif
        if (!state.message.empty()) Label(card, state.message, true);  // why this Profile is signed out (the Hub Mac signed it out; a sign-in that failed) stays above the options
        SignedOutOptions(card, account);
        break;
      case Kind::kSignedIn:
        Label(card, state.name.empty() ? state.email : state.name + u" · " + state.email, false);
        if (!state.message.empty()) Label(card, state.message, true);
        // The Mac that hosts the account's Hub cannot sign out: every other device would lose its Hub. It says why, in one line, and promises no way out: a working Hub cannot be given up or moved yet (mac_sync_policy.h: MaySignOut; issue #274).
        if (const auto blocked = account->SignOutBlockedText(); !blocked.empty()) {
          Note(card, blocked);
        } else {
          Action(card, u"Signed in on this device", u"Sign Out",
                 base::BindRepeating(&SettingsView::SignOutOfAccount, weak_.GetWeakPtr()));
        }
        break;
      case Kind::kSigningOut:
        Label(card, u"Signing out…", true);
        break;
    }
  }
  void SignOutOfAccount() {
    if (!browser_) return;
    auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile());
    if (!account) return;
#if BUILDFLAG(IS_MAC)
    // A person who signs out during a move of their library is told first what that does to it.
    const auto& move = crescent::hosted_move::HostedMove::Get()->view();
    if (GetWidget() && (cloud::CloudAccount::HostedMoveUnderWay() || crescent::hosted_move::CardStandsAlone(move.state, move.can_dismiss))) {
      AskFirst(crescent::hosted_move::ConfirmSignOut(move.direction), base::BindOnce([](base::WeakPtr<SettingsView> self) {
        if (!self || !self->browser_) return;
        if (auto* leaving = cloud::CloudAccount::ForProfile(self->browser_->GetProfile())) leaving->SignOut();
      }, weak_.GetWeakPtr()));
      return;
    }
#endif
    account->SignOut();
  }
  // Settings > Account when this Profile is signed out: Apple, Google and Microsoft sign-in, as Welcome has them (the same native sign-in, CloudAccount::SocialAuth; the same words,
  // cloud_account_policy.h), then Sign in with email, which opens Welcome. Only the providers the account service offers are shown. The sign-in is this Profile's: the account is the one of this
  // window's Profile, the page that asks for the provider's sign-in is opened in that Profile (CloudAccount::SocialAuth refuses a window of another Profile), so a provider session that
  // another Profile has is never the one used.
  void SignedOutOptions(views::View* card, cloud::CloudAccount* account) {
    account->RefreshSocialProviders();  // at most once a minute; a change of the list rebuilds this card
    const std::vector<std::string> providers = cloud::OrderedSocialProviders(account->SocialProviders());
    if (!social_provider_.empty()) {
      // A sign-in is under way: what to do, and the one way out of it.
      Label(card, social_status_, true);
      if (!social_cancelling_) {
        auto* row = Row(card, u"");
        AddPlainButton(row, base::UTF8ToUTF16(std::string(cloud::kSocialCancelText)), base::BindRepeating(&SettingsView::CancelSocialSignIn, weak_.GetWeakPtr()));
      }
      return;
    }
    Label(card, u"Connect this Profile to your Crescent Browser account", false);
    if (!social_status_.empty()) Label(card, social_status_, true);  // how the last sign-in ended
    if (!providers.empty()) {
      auto* row = Row(card, u"");
      for (const std::string& provider : providers) {
        AddPlainButton(row, base::UTF8ToUTF16(cloud::SocialButtonText(provider)), base::BindRepeating(&SettingsView::StartSocialSignIn, weak_.GetWeakPtr(), provider));
      }
    }
    auto* row = Row(card, u"");
    AddPlainButton(row, base::UTF8ToUTF16(std::string(cloud::kEmailSignInText)), base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
                     if (browser) ShowCrescentWelcome(browser.get());
                   }, browser_));
  }
  void AddPlainButton(views::View* row, const std::u16string& text, base::RepeatingClosure action) {
    auto* button = row->AddChildView(std::make_unique<views::LabelButton>(std::move(action), text));
    StyleButton(button);
    button->GetViewAccessibility().SetName(text);
  }
  void StartSocialSignIn(std::string provider) {
    if (!browser_ || !social_provider_.empty() || !cloud::IsSocialProvider(provider)) return;
    auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile());
    if (!account) return;
    social_provider_ = provider;
    social_cancelling_ = false;
    social_status_ = base::UTF8ToUTF16(cloud::SocialWaitingText(provider));
    // The window this Settings belongs to is the one that starts it, so the account, the page it opens and the window it returns to are all this Profile's.
    content::WebContents* contents = browser_->GetTabStripModel() ? browser_->GetTabStripModel()->GetActiveWebContents() : nullptr;
    account->SocialAuth(provider, contents,
                        base::BindRepeating(&SettingsView::SocialBrowserOpened, weak_.GetWeakPtr(), provider),
                        base::BindOnce(&SettingsView::SocialSignInEnded, weak_.GetWeakPtr(), provider));
    QueueSelect(kPageAccount);
  }
  void SocialBrowserOpened(std::string provider, cloud::SocialAuthBrowserLaunch launch) {
    if (social_provider_ != provider || social_cancelling_) return;
    social_status_ = base::UTF8ToUTF16(cloud::SocialProgressText(provider, launch));
    QueueSelect(kPageAccount);
  }
  void SocialSignInEnded(std::string provider, std::string result) {
    if (social_provider_ != provider) return;
    social_provider_.clear();
    social_cancelling_ = false;
    social_status_ = base::UTF8ToUTF16(std::string(cloud::SocialResultText(result)));
    QueueSelect(kPageAccount);
  }
  void CancelSocialSignIn() {
    if (social_provider_.empty() || social_cancelling_ || !browser_) return;
    auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile());
    if (!account) return;
    social_cancelling_ = true;
    account->CancelSocialAuth();  // the answer, "cancelled", ends it (SocialSignInEnded)
  }
  // A removal that waits for the person (mass_removal_policy.h): what is held, and the two answers. `who`: what removed it.
  void HeldRows(views::View* card, const std::vector<mass_removal::Held>& held, const std::string& who,
                base::RepeatingCallback<void(mass_removal::Held, bool)> answer) {
    for (const mass_removal::Held& one : held) {
      Note(card, base::UTF8ToUTF16(mass_removal::Question(one, who)));
      Action(card, base::UTF8ToUTF16(mass_removal::RemoveHint()), base::UTF8ToUTF16(mass_removal::RemoveLabel()), base::BindRepeating(answer, one, true));
      Action(card, base::UTF8ToUTF16(mass_removal::KeepHint()), base::UTF8ToUTF16(mass_removal::KeepLabel()), base::BindRepeating(answer, one, false));
    }
  }
#if BUILDFLAG(IS_MAC)
  bool EmptyProfileForJoin() const {
    if (!browser_) return false;
    auto* profile = browser_->GetProfile();
    auto* manager = g_browser_process->profile_manager();
    if (!profile || !manager) return false;
    auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath());
    if (!entry || !phone_sync::ProfileMayBePublished(profile->IsRegularProfile(), crescent::ProfileIsRestoring(profile),
            IsProfileDirectoryMarkedForDeletion(profile->GetPath()), entry->IsEphemeral())) return false;
    auto* prefs = ProfilePrefs();
    const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
    const auto& folders = prefs->GetDict(kSidebarFoldersPref);
    if (!IsValidWorkspaceRegistry(registry) || !prefs->GetDict(kImportedLibraryPref).empty()) return false;
    const auto* spaces = registry.FindList("spaces");
    if (spaces && spaces->size() > 1) return false;
    const auto* list = folders.FindList("folders");
    if (!folders.empty() && (!list || !list->empty())) return false;
    const auto counts = phone_sync::CountProfilePins(browser_->GetProfile());
    return counts && counts->pins == 0 && counts->favorites == 0;
  }

  void BindJoinProfile(const std::string& remote) {
    if (EmptyProfileForJoin()) {
      // (a Profile whose id is not settled yet binds nothing: the person presses again a moment later)
      if (const std::string local = phone_sync::ProfileSyncIdOf(ProfilePrefs()); !local.empty()) DesktopSyncJoin::Get()->BindQaProfile(local, remote);
    }
  }

  void SubmitHubCode() {
    auto* field = static_cast<views::Textfield*>(join_code_.view());
    if (!field) return;
    std::string code = base::UTF16ToUTF8(field->GetText());
    field->SetText(u"");
    DesktopSyncJoin::Get()->Pair(std::move(code));
  }

  void RememberHubRoute() {
    auto* field = static_cast<views::Textfield*>(join_route_.view());
    if (field) join_route_text_ = field->GetText();
  }
  void VerifyHubRoute() {
    auto* field = static_cast<views::Textfield*>(join_route_.view());
    if (field) join_route_text_ = field->GetText();
    if (!join_route_text_.empty()) DesktopSyncJoin::Get()->VerifyRoute(base::UTF16ToUTF8(join_route_text_));
  }
  void ToggleHubRoute() {
    join_route_open_ = !join_route_open_;
    QueueSelect(kPageAccount);
  }

  // Moving the Hub to this computer (issue #274; crescent/hub_move.h, docs/design/hub-switch.md section 8): on a joined computer, the row that makes it the Hub, what the move is doing, and what it ended in.
  void HubMoveSubscribe() {
    auto* move = crescent::hub_move::HubMove::Get();
    if (!hub_move_subscription_) {
      hub_move_subscription_ = move->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    // A move turns the Hub's card into a joined computer's and back: the page is drawn again when the pairing or the Mac's sync changes too, whichever card it was built
    // as (the old Hub's page was left showing "Phone sync is off" after its demote, until the person opened the page again; found on two real Macs, 2026-12-08).
    if (!join_subscription_) {
      join_subscription_ = DesktopSyncJoin::Get()->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    if (!mac_sync_subscription_) {
      mac_sync_subscription_ = crescent::mac_sync::MacSync::Get()->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
  }
  // What a move ended in, until the person dismisses it: on either card.
  void HubMoveNotice(views::View* card) {
    HubMoveSubscribe();
    const auto view = crescent::hub_move::HubMove::Get()->view();
    if (!view.notice.empty()) Action(card, view.notice, u"Dismiss", base::BindRepeating([] { crescent::hub_move::HubMove::Get()->DismissNotice(); }));
  }
  void HubMoveRows(views::View* card) {
    HubMoveNotice(card);
    auto* move = crescent::hub_move::HubMove::Get();
    const auto view = move->view();
    if (view.active) {
      if (view.may_cancel) Action(card, view.text, u"Cancel", base::BindRepeating([] { crescent::hub_move::HubMove::Get()->Cancel(); }));
      else Note(card, view.text);
      return;
    }
    std::string hub_name;
    const crescent::hub_move::Blocker blocker = move->BlockerNow(&hub_name);
    auto* button = Action(card, base::UTF8ToUTF16(crescent::hub_move::RowText(hub_name)), base::UTF8ToUTF16(std::string(crescent::hub_move::kMakeHubButton)),
                          base::BindRepeating(&SettingsView::MakeThisTheHub, weak_.GetWeakPtr()));
    button->SetEnabled(blocker == crescent::hub_move::Blocker::kNone && !hub_move_checking_);
    if (blocker != crescent::hub_move::Blocker::kNone) Note(card, base::UTF8ToUTF16(crescent::hub_move::BlockerText(blocker, hub_name)));
    if (!view.failure.empty()) Action(card, view.failure, u"Dismiss", base::BindRepeating([] { crescent::hub_move::HubMove::Get()->DismissFailure(); }));
  }
  // The Hub computer's side (the Phone sync card of an account's Hub): what it is doing while a device moves it, and the row that says how to move it.
  // True when the move is under way here, and nothing else of the card is offered meanwhile (a device added or a Recovery Kit made during it would be lost in it).
  bool HubMoveHubRows(views::View* card, bool account_hub) {
    HubMoveNotice(card);
    const auto view = crescent::hub_move::HubMove::Get()->view();
    if (view.active && view.from) {
      Note(card, view.text);
      return true;
    }
    if (account_hub) {
      Label(card, base::UTF8ToUTF16(std::string(crescent::hub_move::kHubRowText)));
      Note(card, base::UTF8ToUTF16(std::string(crescent::hub_move::kHubNoteText)));
    }
    return false;
  }
  void MakeThisTheHub() {
    if (hub_move_checking_ || !browser_ || !GetWidget()) return;
    hub_move_checking_ = true;
    crescent::hub_move::HubMove::Get()->DismissFailure();
    crescent::hub_move::HubMove::Get()->Check(base::BindOnce(&SettingsView::OnHubMovePlan, weak_.GetWeakPtr()));
    QueueSelect(kPageAccount);
  }
  void OnHubMovePlan(crescent::hub_move::Plan plan) {
    hub_move_checking_ = false;
    if (!plan.ok || !browser_ || !GetWidget()) {
      if (plan.ok) crescent::hub_move::HubMove::Get()->Cancel();  // the window went away while it was asked: nothing was confirmed
      QueueSelect(kPageAccount);
      return;
    }
    ui::DialogModel::Builder builder;
    builder.SetTitle(base::UTF8ToUTF16(std::string(crescent::hub_move::kConfirmTitle)));
    const std::string body = crescent::hub_move::ConfirmBody(plan.hub_name, plan.to_add, plan.kept_here, plan.cannot_follow);
    size_t start = 0;
    while (start <= body.size()) {
      const size_t end = body.find('\n', start);
      const std::string line = body.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (!line.empty()) builder.AddParagraph(ui::DialogModelLabel(base::UTF8ToUTF16(line)));
      if (end == std::string::npos) break;
      start = end + 1;
    }
    builder.AddOkButton(base::BindOnce([] { crescent::hub_move::HubMove::Get()->Confirm(); }),
                        ui::DialogModel::Button::Params().SetLabel(base::UTF8ToUTF16(std::string(crescent::hub_move::kConfirmButton))))
        .AddCancelButton(base::BindOnce([] { crescent::hub_move::HubMove::Get()->Cancel(); }))
        // Closed any other way (the window's close, the parent going away): the Hub's prepared move is let go at once, not after the confirmation's wait runs out.
        .SetCloseActionCallback(base::BindOnce([] { crescent::hub_move::HubMove::Get()->Cancel(); }));
    constrained_window::ShowBrowserModal(builder.Build(), GetWidget()->GetNativeWindow());
    QueueSelect(kPageAccount);
  }

  // ---- Moving the whole library to or from Crescent Cloud (crescent/hosted_move.h). Every sentence and choice of button is hosted_move_text.h's. ----
  // The card of a move under way or just over. True while it stands in place of the page's other sync cards.
  bool HostedMoveCards() {
    if (browser_->GetProfile()->IsOffTheRecord() || browser_->GetProfile()->IsGuestSession()) return false;
    auto* move = crescent::hosted_move::HostedMove::Get();
    if (!hosted_move_subscription_) {
      hosted_move_subscription_ = move->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    const auto& state = move->view();
    if (const auto card = crescent::hosted_move::CardFor(crescent::plan_end::MoveFactsOf(state))) {
      Header(u"Your library");
      hosted_move_card_ = body_->AddChildView(std::make_unique<HostedMoveCard>(base::BindRepeating(&SettingsView::OnHostedMoveButton, weak_.GetWeakPtr())));
      ShowHostedMove(*card);
    }
    hosted_move_page_ = HostedMovePage();
    return crescent::hosted_move::CardStandsAlone(state.state, state.can_dismiss);
  }
  void ShowHostedMove(const crescent::hosted_move::Card& card) {
    const auto& state = crescent::hosted_move::HostedMove::Get()->view();
    if (!card.kit) hosted_move_kit_note_.clear();
    hosted_move_card_->Show(card, base::UTF8ToUTF16(state.kit_code), hosted_move_kit_note_);
    // Spoken when the move comes to something else: not for each file or each new figure of free space, and never the Kit.
    const std::string now = card.title + "\n" + card.status + "\n" + state.problem;
    if (!hosted_move_said_.empty() && now != hosted_move_said_)
      hosted_move_card_->GetViewAccessibility().AnnouncePolitely(base::UTF8ToUTF16(card.title + ". " + card.status + " " + card.advice));
    hosted_move_said_ = now;
  }
  // Everything on the account page around the move's card: whether there is one, whether it stands alone, and what the account's card says.
  std::u16string HostedMovePage() {
    const auto& state = crescent::hosted_move::HostedMove::Get()->view();
    std::u16string page = base::NumberToString16(state.state == "idle" ? 0 : crescent::hosted_move::CardStandsAlone(state.state, state.can_dismiss) ? 1 : 2);
    if (auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile())) {
      const cloud::AccountView view = account->View();
      for (const std::u16string& part : {base::NumberToString16(static_cast<int>(view.kind)), view.name, view.email, view.message, account->SignOutBlockedText(),
                                         base::UTF8ToUTF16(social_provider_), social_status_, base::NumberToString16(social_cancelling_ ? 1 : 0),
                                         base::NumberToString16(account->SocialProviders().size())}) {
        page += u'\n';
        page += part;
      }
    }
    return page;
  }
  // True when all that may have changed is what a card standing alone says: it is changed where it is, and the focus, the selection and the place in the page stay.
  bool UpdateHostedMoveInPlace() {
    if (!hosted_move_card_) return false;
    const auto& state = crescent::hosted_move::HostedMove::Get()->view();
    if (!crescent::hosted_move::CardStandsAlone(state.state, state.can_dismiss) || HostedMovePage() != hosted_move_page_) return false;
    const auto card = crescent::hosted_move::CardFor(crescent::plan_end::MoveFactsOf(state));
    if (!card) return false;
    ShowHostedMove(*card);
    return true;
  }
  void OnHostedMoveButton(crescent::hosted_move::Button button) {
    using Button = crescent::hosted_move::Button;
    auto* move = crescent::hosted_move::HostedMove::Get();
    switch (button) {
      case Button::kRetry: move->Retry(); break;
      case Button::kCancel: move->Cancel(); break;
      case Button::kDismiss: move->Dismiss(); break;
      case Button::kKitSaved: move->KitSaved(); break;
      case Button::kAccountPage: OpenAccountPage(); break;
      case Button::kCopyKit: CopyHostedMoveKit(); break;
      case Button::kSaveKit: SaveHostedMoveKit(); break;
    }
  }
  void OpenAccountPage() { platform_util::OpenExternal(cloud::CloudAccount::ServiceOrigin()); }
  void CopyHostedMoveKit() {
    const std::string kit = crescent::hosted_move::HostedMove::Get()->view().kit_code;
    if (kit.empty()) return;
    {
      ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
      writer.MarkAsConfidential();
      writer.WriteText(base::UTF8ToUTF16(kit));
    }
    hosted_move_kit_note_ = u"Recovery Kit copied.";
    QueueSelect(kPageAccount);
  }
  void SaveHostedMoveKit() {
    if (!browser_ || !GetWidget()) return;
    phone_sync::SaveRecoveryKitFile(browser_->GetTabStripModel()->GetActiveWebContents(), GetWidget()->GetNativeWindow(),
        base::BindRepeating([] { return crescent::hosted_move::HostedMove::Get()->view().kit_code; }),
        base::BindOnce([](base::WeakPtr<SettingsView> self) { return self && self->section_ == kPageAccount; }, weak_.GetWeakPtr()),
        base::BindOnce([](base::WeakPtr<SettingsView> self, phone_sync::KitFileResult result) {
          if (!self || result == phone_sync::KitFileResult::kCancelled) return;
          self->hosted_move_kit_note_ = result == phone_sync::KitFileResult::kSaved ? u"Recovery Kit file saved."
                                                                                    : u"Couldn’t save the Recovery Kit file. Try again.";
          self->QueueSelect(kPageAccount);
        }, weak_.GetWeakPtr()));
  }
  // What a Crescent Cloud plan that ends asks of the person, or says of where the library went (crescent/plan_end_text.h), and the list of computers to choose from in its place.
  // True when the account has such a plan, so that the page offers no other move of the library.
  bool PlanEndCard() {
    if (browser_->GetProfile()->IsOffTheRecord() || browser_->GetProfile()->IsGuestSession()) return false;
    auto* plan = crescent::plan_end::PlanEnd::Get();
    if (!plan_end_subscription_) {
      plan_end_subscription_ = plan->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        // (The service says more than the card does: only a card that would differ is drawn again, so the focus and the place in the page stay.)
        if (!view || view->section_ != kPageAccount) return;
        std::string page = view->PlanEndPage();
        if (page == view->plan_end_page_) return;
        view->plan_end_page_ = std::move(page);  // drawn once for a change, also while the move’s card stands in this one’s place
        view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    plan_end_page_ = PlanEndPage();
    // The service speaks for the account signed in; a window with none has nothing to say of its plan. (A case QA shows is drawn for any.)
    if (!plan->shown()) {
      auto* account = SyncAccount();
      if (!account || account->View().kind != cloud::AccountView::Kind::kSignedIn) return false;
    }
    const crescent::plan_end::Facts facts = crescent::plan_end::ScreenFacts();
    const bool has_plan = facts.view.signed_in && facts.view.known && !facts.view.phase.empty() && facts.view.phase != "none";
    if (facts.view.unreachable || facts.view.phase == "none") plan_end_list_ = false;  // nothing can be chosen then
    const auto card = crescent::plan_end::SettingsFor(facts);
    if (plan_end_list_) {
      PlanEndList(facts);
      return true;
    }
    if (!card) return has_plan;
    Header(u"Crescent Cloud plan");
    auto* group = Card();
    for (const std::string& line : card->lines) Label(group, base::UTF8ToUTF16(line));
    if (!plan_end_chosen_.empty() && (plan->shown() || (facts.view.target && facts.view.target->id == plan_end_chosen_)))
      Note(group, base::UTF8ToUTF16(crescent::plan_end::ChosenText(plan_end_chosen_name_)));
    if (!card->note.empty()) Note(group, base::UTF8ToUTF16(card->note));
    if (!card->buttons.empty()) {
      auto* row = Row(group, u"");
      for (const crescent::plan_end::Button& button : card->buttons)
        AddPlainButton(row, base::UTF8ToUTF16(button.label), base::BindRepeating(&SettingsView::OnPlanEndButton, weak_.GetWeakPtr(), button.action));
    }
    return has_plan;
  }
  void PlanEndList(const crescent::plan_end::Facts& facts) {
    const crescent::plan_end::ComputerList list = crescent::plan_end::ListFor(facts);
    Header(base::UTF8ToUTF16(list.title));
    auto* group = Card();
    if (!list.empty.empty()) Label(group, base::UTF8ToUTF16(list.empty));
    for (const crescent::plan_end::ComputerRow& computer : list.rows) {
      const std::u16string name = base::UTF8ToUTF16(computer.name);
      const std::u16string choose = base::UTF8ToUTF16(crescent::plan_end::kChooseRow);
      auto* button = Action(group, name, choose, base::BindRepeating(&SettingsView::ChoosePlanEndComputer, weak_.GetWeakPtr(), computer.id, computer.name),
                            choose + u" " + name + u", " + base::UTF8ToUTF16(computer.detail));
      if (auto* row = views::AsViewClass<SettingsRow>(button->parent())) row->AddSubtitle(base::UTF8ToUTF16(computer.detail));
    }
    if (!facts.view.error.empty()) Note(group, base::UTF8ToUTF16(crescent::plan_end::CodeText(facts.view.error, facts.view)));
    AddPlainButton(Row(group, u""), base::UTF8ToUTF16(crescent::plan_end::kBack), base::BindRepeating([](base::WeakPtr<SettingsView> self) {
      if (!self) return;
      self->plan_end_list_ = false;
      self->QueueSelect(kPageAccount);
    }, weak_.GetWeakPtr()));
  }
  // What the card or the list in its place says now, to tell whether it must be drawn again.
  std::string PlanEndPage() {
    const crescent::plan_end::Facts facts = crescent::plan_end::ScreenFacts();
    std::string page = facts.view.phase + "\n" + facts.view.error + "\n";
    if (const auto card = crescent::plan_end::SettingsFor(facts)) {
      for (const std::string& line : card->lines) page += line + "\n";
      page += card->note + "\n";
      for (const crescent::plan_end::Button& button : card->buttons) page += button.label + "\n";
    }
    if (plan_end_list_)
      for (const crescent::plan_end::ComputerRow& computer : crescent::plan_end::ListFor(facts).rows) page += computer.id + computer.name + computer.detail + "\n";
    return page;
  }
  void OnPlanEndButton(crescent::plan_end::Action action) {
    using Action = crescent::plan_end::Action;
    auto* plan = crescent::plan_end::PlanEnd::Get();
    plan_end_chosen_.clear();
    switch (action) {
      case Action::kChoose:
        plan_end_list_ = true;
        QueueSelect(kPageAccount);
        break;
      case Action::kClaim: plan->Claim(PlanEndDone()); break;
      case Action::kSpaceRetry: plan->SpaceCheck(/*later=*/false, PlanEndDone()); break;
      case Action::kLater: plan->SpaceCheck(/*later=*/true, PlanEndDone()); break;
      case Action::kResume: plan->ResumePlan(PlanEndDone()); break;
      case Action::kCancelPlan:
        AskFirst(crescent::plan_end::ConfirmCancel(crescent::plan_end::ScreenFacts()), base::BindOnce(&SettingsView::CancelCrescentPlan, weak_.GetWeakPtr()));
        break;
      case Action::kCancelAgain: CancelCrescentPlan(); break;
      case Action::kRead: plan->Read(); break;
      case Action::kAccountPage: OpenAccountPage(); break;
      case Action::kSignOut: plan->SignOut(); break;
      // The move's own buttons are on its card, and on the panel that covers the browser.
      case Action::kMoveRetry:
      case Action::kSaveKit:
      case Action::kCopyKit:
      case Action::kKitSaved:
      case Action::kCancelMove: break;
    }
  }
  void CancelCrescentPlan() { crescent::plan_end::PlanEnd::Get()->CancelPlan(PlanEndDone()); }
  // The card is drawn again when a choice has had its answer: what became of it is in the view.
  crescent::plan_end::PlanEnd::Done PlanEndDone() {
    return base::BindOnce([](base::WeakPtr<SettingsView> self, std::string) {
      if (self) self->QueueSelect(kPageAccount);
    }, weak_.GetWeakPtr());
  }
  void ChoosePlanEndComputer(const std::string& computer, const std::string& name) {
    crescent::plan_end::PlanEnd::Get()->Retarget(computer, base::BindOnce([](base::WeakPtr<SettingsView> self, std::string id, std::string chosen, std::string code) {
      if (!self) return;
      // "changed": someone else chose a moment ago, so the list stays, with that said on it.
      if (code != "changed") self->plan_end_list_ = false;
      if (code.empty()) {
        self->plan_end_chosen_ = id;
        self->plan_end_chosen_name_ = chosen;
      }
      self->QueueSelect(kPageAccount);
    }, weak_.GetWeakPtr(), computer, name));
  }
  // The offer to start a move, under the sync card: only one that can start, or what stands in its way.
  void HostedMoveOfferCard() {
    if (browser_->GetProfile()->IsOffTheRecord() || browser_->GetProfile()->IsGuestSession()) return;
    const std::string qa = crescent::hosted_move::HostedMove::Get()->view().qa_offer;
    const auto offer = crescent::hosted_move::OfferFor(qa.empty() ? HostedMoveOfferFacts()
                                                                  : crescent::hosted_move::QaOfferFacts(qa).value_or(crescent::hosted_move::OfferFacts()));
    if (!offer) return;
    Header(u"Move your library");
    auto* card = Card();
    const std::u16string text = base::UTF8ToUTF16(offer->text);
    if (offer->move) {
      auto* button = Action(card, text, base::UTF8ToUTF16(crescent::hosted_move::MoveButtonText(offer->direction)),
                            base::BindRepeating(&SettingsView::ConfirmHostedMove, weak_.GetWeakPtr(), offer->direction));
      button->SetEnabled(!hosted_move_starting_);
    } else if (offer->account_page || offer->check_again) {
      auto* row = Row(card, text);
      if (offer->account_page) {
        AddPlainButton(row, base::UTF8ToUTF16(crescent::hosted_move::ButtonText(crescent::hosted_move::Button::kAccountPage)),
                       base::BindRepeating(&SettingsView::OpenAccountPage, weak_.GetWeakPtr()));
      }
      if (offer->check_again) {
        AddPlainButton(row, base::UTF8ToUTF16(crescent::hosted_move::ButtonText(crescent::hosted_move::Button::kRetry)),
                       base::BindRepeating(&SettingsView::CheckCloudPlanAgain, weak_.GetWeakPtr()));
      }
    } else {
      Note(card, text);
    }
    if (!hosted_move_refused_.empty()) Note(card, hosted_move_refused_);
  }
  crescent::hosted_move::OfferFacts HostedMoveOfferFacts() {
    crescent::hosted_move::OfferFacts facts;
    auto* account = SyncAccount();
    if (!account || account->View().kind != cloud::AccountView::Kind::kSignedIn) return facts;
    facts.signed_in = true;
    facts.several_accounts = !cloud::CloudAccount::SignedInProfilesShareOneAccount();
    facts.cloud_available = account->HostedAvailable();
    facts.hub_here = account->HostsHubHere();
    facts.cloud_computer = !facts.hub_here && account->UsesHostedSync() && account->ReplicaJoined();
    facts.hub_move = cloud::CloudAccount::HubMoveUnderWay();
    facts.move_kept = cloud::CloudAccount::HostedMoveUnderWay();
    const phone_sync::View host = phone_sync::PhoneSync::Get()->view();
    facts.hub_running = host.kind == phone_sync::View::Kind::kOn;
    facts.kit_unsaved = !host.kit.empty() || !host.recovery_kit_saved;
    if (facts.hub_here && facts.cloud_available) {
      AskCloudPlan(account);
      facts.plan = cloud_plan_;
    }
    return facts;
  }
  // What the accounts service says of this account's Crescent Cloud access: asked once for a Settings window, and again when the person asks.
  void AskCloudPlan(cloud::CloudAccount* account) {
    const std::u16string who = account->View().email;
    if (cloud_plan_for_ == who) return;
    cloud_plan_for_ = who;
    cloud_plan_ = crescent::hosted_move::CloudPlan::kUnknown;
    account->HostedEntitlement(base::BindOnce([](base::WeakPtr<SettingsView> self, std::u16string asked, base::DictValue reply) {
      if (!self || self->cloud_plan_for_ != asked) return;
      const std::string* state = reply.FindString("state");
      const std::string* error = reply.FindString("error");
      self->cloud_plan_ = crescent::hosted_move::CloudPlanFrom(state ? *state : std::string(), error ? *error : std::string());
      self->QueueSelect(kPageAccount);
    }, weak_.GetWeakPtr(), who));
  }
  void CheckCloudPlanAgain() {
    cloud_plan_for_.reset();
    QueueSelect(kPageAccount);
  }
  // A question with the sentences of `confirm`; `yes` runs only when the person says so.
  void AskFirst(const crescent::hosted_move::Confirm& confirm, base::OnceClosure yes) {
    if (!GetWidget()) return;
    ui::DialogModel::Builder builder;
    builder.SetTitle(base::UTF8ToUTF16(confirm.title));
    for (const std::string& line : confirm.lines) builder.AddParagraph(ui::DialogModelLabel(base::UTF8ToUTF16(line)));
    builder.AddOkButton(std::move(yes), ui::DialogModel::Button::Params().SetLabel(base::UTF8ToUTF16(confirm.button)))
        .AddCancelButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(base::UTF8ToUTF16(confirm.cancel)));
    constrained_window::ShowBrowserModal(builder.Build(), GetWidget()->GetNativeWindow());
  }
  void ConfirmHostedMove(const std::string& direction) {
    if (hosted_move_starting_) return;
    hosted_move_refused_.clear();
    AskFirst(crescent::hosted_move::ConfirmMove(direction), base::BindOnce(&SettingsView::StartHostedMove, weak_.GetWeakPtr(), direction));
  }
  void StartHostedMove(const std::string& direction) {
    hosted_move_starting_ = true;
    hosted_move_wants_focus_ = true;  // the card takes the focus the move button had
    auto done = base::BindOnce([](base::WeakPtr<SettingsView> self, std::string refused) {
      if (!self) return;
      self->hosted_move_starting_ = false;
      self->hosted_move_refused_ = base::UTF8ToUTF16(crescent::hosted_move::StartRefusedText(refused));
      if (!refused.empty()) self->hosted_move_wants_focus_ = false;
      self->QueueSelect(kPageAccount);
    }, weak_.GetWeakPtr());
    auto* move = crescent::hosted_move::HostedMove::Get();
    if (direction == "upload") move->StartUpload(std::move(done));
    else move->StartHome(/*choice_version=*/0, std::move(done));
  }

  // What this Mac does with its Hub's library once it has joined (crescent/mac_sync.h): one line for where it is, the one choice for a Profile with its own library, and Sync now.
  void MacSyncRows(views::View* card) {
    MacSyncStatusRows(card);
    auto* sync = crescent::mac_sync::MacSync::Get();
    const auto view = sync->view();
    using Phase = crescent::mac_sync::View::Phase;
    if (view.phase == Phase::kOff || view.phase == Phase::kWaiting) return;
    ShareRows(card);  // this computer's open tabs go to the Hub like the Hub computer's do
    const bool cloud_sync = DesktopSyncJoin::Get()->view().hosted;
    // Who holds the library, in the words of a sentence.
    const std::string holder = cloud_sync ? "Crescent Cloud" : "your Hub";
    // What the person is told and keeps until they dismiss it (a Space that went because another device deleted it, a Profile the Hub deleted).
    for (const auto& notice : view.notices) {
      Action(card, base::UTF8ToUTF16(notice.text), u"Dismiss",
             base::BindRepeating([](std::string id) { crescent::mac_sync::MacSync::Get()->DismissNotice(id); }, notice.id));
    }
    // A removal that waits for the person (a Hub that removed most of a Profile with no mark that a person did it).
    HeldRows(card, view.held, view.hub_name.empty() ? holder : view.hub_name,
             base::BindRepeating([](mass_removal::Held shown, bool remove) { crescent::mac_sync::MacSync::Get()->AnswerHeld(std::move(shown), remove); }));
    // Hub Profiles this Mac has no Profile for: an Add row each. A Profile that was made for one and has no window yet says so.
    for (const auto& profile : view.addable) {
      Action(card, base::UTF8ToUTF16((profile.name.empty() ? std::string("A Profile") : profile.name) + " · on " + holder + ", not on this Mac"), u"Add",
             base::BindRepeating([](std::string remote, base::WeakPtr<BrowserWindowInterface> window) { crescent::mac_sync::MacSync::Get()->AddHubProfile(remote, window); },
                                 profile.id, browser_));
    }
    for (const std::string& name : view.waiting_profiles) Note(card, base::UTF8ToUTF16(name + " · opens with " + (cloud_sync ? "your library" : "your Hub’s library")));
    // A Profile that syncs but is not getting everything: said here, never "Up to date" (crescent/unplaced_policy.h).
    for (const auto& unplaced : view.unplaced) {
      Note(card, base::UTF8ToUTF16(crescent::mac_sync::UnplacedText(unplaced.name, unplaced.count, holder)));
    }
    // A Profile whose send was refused rests a few minutes and is tried again; the others sync as usual.
    for (const std::string& name : view.refused) {
      Note(card, base::UTF8ToUTF16("Changes in " + name + " couldn’t be sent to " + holder + " just now. This Mac tries again in a few minutes, and everything else keeps syncing."));
    }
  }

  void MacSyncStatusRows(views::View* card) {
    auto* sync = crescent::mac_sync::MacSync::Get();
    if (!mac_sync_subscription_) {
      mac_sync_subscription_ = sync->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    using Phase = crescent::mac_sync::View::Phase;
    const auto view = sync->view();
    const bool hosted = DesktopSyncJoin::Get()->view().hosted;
    const std::u16string hub = hosted ? u"Crescent Cloud"
        : view.hub_name.empty() ? u"your Hub Mac" : base::UTF8ToUTF16(view.hub_name);
    auto plural = [](int n, const char16_t* one, const char16_t* many) { return base::NumberToString16(n) + u" " + (n == 1 ? one : many); };
    auto sync_now = [&] {
      Action(card, hosted ? u"Ask Crescent Cloud for what is new, and send what changed on this Mac."
                          : u"Ask your Hub for what is new, and send what changed on this Mac.", u"Sync now",
             base::BindRepeating([] { crescent::mac_sync::MacSync::Get()->SyncNowAsked(); }));
    };
    switch (view.phase) {
      case Phase::kOff:
        return;
      case Phase::kWaiting:
        Note(card, hosted ? u"Waiting for Crescent Cloud’s first answer." : u"Waiting for your Hub’s first answer.");
        return;
      case Phase::kUpdateHub:
        Note(card, hosted ? u"Update Crescent Browser on your first Mac to sync this Mac." : u"Update Crescent Browser on your Hub Mac to sync this Mac.");
        return;
      case Phase::kChoose:
        Label(card, u"This Mac already has Spaces and pins.");
        Action(card, u"Your " + plural(view.own_spaces, u"Space", u"Spaces") + u" and " + plural(view.own_pins, u"pin", u"pins") +
                         (hosted ? u" join the ones in Crescent Cloud and appear on your other devices. Nothing is removed."
                                 : u" join the ones on your Hub and appear on your other devices. Nothing is removed."),
               hosted ? u"Add this Mac’s Spaces to Crescent Cloud" : u"Add this Mac’s Spaces to my Hub",
               base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> window) {
                 crescent::mac_sync::MacSync::Get()->Choose(crescent::mac_sync::Choice::kMerge, window);
               }, browser_));
        Action(card, hosted ? u"Your Crescent Cloud library opens in a new Profile. This one stays as it is and does not sync."
                            : u"Your Hub’s library opens in a new Profile. This one stays as it is and does not sync.", u"Keep them on this Mac only",
               base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> window) {
                 crescent::mac_sync::MacSync::Get()->Choose(crescent::mac_sync::Choice::kKeep, window);
               }, browser_));
        return;
      case Phase::kLinking:
      case Phase::kSyncing:
        Label(card, u"Syncing with " + hub + (view.hub_nodes > 0 && view.made_here < view.hub_nodes
                                                 ? u" · " + base::NumberToString16(view.made_here) + u" of " + base::NumberToString16(view.hub_nodes)
                                                 : std::u16string()));
        return;
      case Phase::kUpToDate:
        Label(card, u"Syncing with " + hub + u" · " +
                         (view.unsent > 0 ? plural(view.unsent, u"change", u"changes") + u" to send"
                          : !view.unplaced.empty() ? std::u16string(u"Not everything fits here yet")
                                                   : std::u16string(u"Up to date")));
        sync_now();
        return;
      case Phase::kHubSilent:
        // One short line: while this Mac looks for its Hub on the network (it may have another address now: hub_rediscovery.h) that is the line, else the Hub is simply not answering.
        // (a Mac the system will not let onto the local network says how to allow it, once: nothing searches again by itself)
        if (view.finding_hub) Note(card, base::UTF8ToUTF16(crescent::rediscovery::StatusLine(true)));
        else if (view.local_network_denied) Note(card, base::UTF8ToUTF16(crescent::rediscovery::LocalNetworkDeniedLine()));
        else if (!HostedFollow::Get()->view().waiting)  // (a library that moved has its own sentence at the top of the card: FollowWaitingRow)
          Note(card, hosted ? u"Crescent Cloud is unreachable. This Mac keeps its edits and retries." : u"Your Hub isn’t answering. Changes on this Mac sync when it does.");
        sync_now();
        return;
      case Phase::kNeedsWindow:
        Note(card, hosted ? u"Opens with your Crescent Cloud library. Open a window of the linked Profile to bring it in."
                          : u"Opens with your Hub’s library. Open a window of the linked Profile to bring it in.");
        return;
      case Phase::kError:
        if (view.error == "DEVICE_REVOKED") {
          // The Hub Mac removed this Mac from its device list: nothing here is removed, and nothing more is sent or brought in.
          Note(card, hosted ? std::u16string(u"This Mac was removed from your Crescent Cloud library. Everything on this Mac stays as it is, and nothing more is sent.")
                            : base::UTF8ToUTF16(crescent::mac_sync::kRemovedByHubText));
          return;
        }
        if (view.error == "PROFILE_MISSING") {
          Note(card, hosted ? u"The Profile your first Mac syncs from is not in Crescent Cloud (it may have been deleted there). Nothing was changed on this Mac."
                            : u"The Profile your Hub Mac syncs from is not on your Hub (it may have been deleted there). Nothing was changed on this Mac.");
          return;
        }
        if (view.error.rfind("EXPORT_FAILED", 0) == 0) {
          Note(card, hosted ? u"This Mac’s Spaces and pins could not be saved to a file before joining, so nothing was merged into Crescent Cloud. Free some disk space or open a window of the Profile, then press Sync now."
                            : u"This Mac’s Spaces and pins could not be saved to a file before joining, so nothing was merged into your Hub. Free some disk space or open a window of the Profile, then press Sync now.");
          sync_now();
          return;
        }
        Note(card, u"Sync stopped: " + base::UTF8ToUTF16(view.error));
        sync_now();
        return;
    }
  }

  // The account that holds this Mac's sync: the signed-in account's own Profile, whichever Profile's window Settings is in (a Profile of this Mac that syncs through its Hub link is not signed in
  // itself); this window's own Profile when no single account is signed in.
  cloud::CloudAccount* SyncAccount() const {
    Profile* account_profile = crescent::mac_sync::MacSync::Get()->AccountProfile();
    return cloud::CloudAccount::ForProfile(account_profile ? account_profile : browser_->GetProfile());
  }

  void AskHubAgainRow(views::View* card, const std::u16string& why) {
    Action(card, why, u"Ask Again", base::BindRepeating([](base::WeakPtr<SettingsView> view) {
      if (auto* account = view ? view->SyncAccount() : nullptr) account->AskHubAgain();
    }, weak_.GetWeakPtr()));
  }
  void JoinHubCard(views::View* card) {
    auto* join = DesktopSyncJoin::Get();
    if (!join_subscription_) {
      join_subscription_ = join->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    join->StartIfEnabled();
    FollowWaitingRow(card);
    auto state = join->view();
    const bool qa = DesktopSyncJoin::QaEnabled();
    // (A Mac the Hub removed says so in words below, never by its code.)
    // (A Hub that cannot be reached says so in words below, "Your Hub isn’t answering…", never by its code; found on a real Mac while the Hub Mac was quit, 2026-12-06.)
    if (!state.error.empty() && state.phase != "revoked" && state.error != "DEVICE_REVOKED" && state.error != "PAIRING_DENIED" && state.error != "INVITATION_ENDED" && state.error != "UNAVAILABLE" && state.error != "HUB_MOVED" &&
        state.error != state.route_error)
      Note(card, u"Sync error: " + base::UTF8ToUTF16(state.error));
    auto action = [&](std::u16string description, std::u16string text, void (DesktopSyncJoin::*method)()) {
      Action(card, description, text, base::BindRepeating(method, base::Unretained(join)));
    };
    // A joined Mac stays on its page while a pull or a look runs (it is busy for seconds at a time while the Hub does not answer): the discovery line and Verify route stay, and a typed address waits for the action
    // under way (DesktopSyncJoin::VerifyRoute). The other pages have nothing to show until what they wait for is done.
    const bool joined_page = !(state.phase == "hostData" || state.phase == "unavailable" || state.phase == "paused" || state.phase.empty() || state.phase == "idle" || state.phase == "pairing" || state.phase == "revoked");
    if (state.busy && !joined_page) { Note(card, u"Working…"); return; }
    if (state.phase == "hostData" || state.phase == "unavailable") {
      Note(card, u"Open a fresh QA user data directory to join a Hub.");
      return;
    }
    if (state.phase == "paused") {
      action(u"Connection paused", u"Resume", &DesktopSyncJoin::Resume);
      return;
    }
    if (state.phase.empty() || state.phase == "idle") {
      const auto* denied_account = SyncAccount();
      if (!qa && (state.error == "PAIRING_DENIED" || (denied_account && denied_account->HubDenied()))) {
        AskHubAgainRow(card, u"Your Hub didn’t allow this Mac. Nothing on this Mac changed.");
        return;
      }
      if (!qa) { Note(card, u"Waiting for your registered Hub to connect."); return; }
      auto* field = Item(card)->AddChildView(std::make_unique<views::Textfield>());
      field->SetTextInputType(ui::TEXT_INPUT_TYPE_PASSWORD);
      field->SetPlaceholderText(u"Pairing code from the Hub");
      field->GetViewAccessibility().SetName(u"Hub pairing code");
      join_code_.SetView(field);
      Action(card, u"Paste the Hub’s one-time pairing code.", u"Join Hub",
             base::BindRepeating(&SettingsView::SubmitHubCode, weak_.GetWeakPtr()));
      if (!state.error.empty() || !state.vault.empty())
        action(u"Discard an unfinished local enrollment.", u"Abandon attempt", &DesktopSyncJoin::CancelPairing);
      return;
    }
    if (state.phase == "pairing") {
      if (!qa && state.error == "INVITATION_ENDED") {
        AskHubAgainRow(card, u"Nobody answered on your Hub in time.");
        return;
      }
      if (!qa) {
        Note(card, u"Waiting for your Hub. Choose Allow in the window that opened on the computer that is your Hub." +
                       (state.check_number.empty() ? std::u16string() : u" It shows " + base::UTF8ToUTF16(state.check_number) + u"."));
        return;
      }
      if (!state.check_number.empty()) Label(card, u"Compare on the Hub: " + base::UTF8ToUTF16(state.check_number));
      action(u"Approve this Mac on the Hub after the numbers match.", u"Check approval", &DesktopSyncJoin::CheckApproval);
      action(u"The Hub may still show the original request.", u"Abandon attempt", &DesktopSyncJoin::CancelPairing);
    } else if (state.phase == "revoked") {
      // (A signed-in Mac that learns this is signed out at once, and told in the sign-in card: CloudAccount::CheckRemovedByHub. This is the few seconds before that, and the QA enrollment.)
      Note(card, base::UTF8ToUTF16(crescent::mac_sync::kRemovedByHubText));
    } else {
      // The Hub's address, folded to one row: the Mac finds its Hub by itself, and typing another route by hand is rarely needed, so the field waits
      // behind "Change…" (owner, 2026-12-07: Settings pages stay short).
      const std::u16string address = state.route_verified ? base::UTF8ToUTF16(state.host) + u":" + base::NumberToString16(state.port) : u"not verified yet";
      if (state.route_verified && join_route_text_ == address) join_route_text_.clear();  // (the typed address is the route now)
      auto* change = Row(card, u"Hub address: " + address)->AddChildView(std::make_unique<views::LabelButton>(
          base::BindRepeating(&SettingsView::ToggleHubRoute, weak_.GetWeakPtr()), join_route_open_ ? u"Done" : u"Change…"));
      StyleButton(change);
      change->GetViewAccessibility().SetName(join_route_open_ ? u"Hide the Hub address field" : u"Change the Hub address");
      if (join_route_open_) change->GetViewAccessibility().SetIsExpanded();
      else change->GetViewAccessibility().SetIsCollapsed();
      if (join_route_open_) {
        auto* route = Item(card);
        auto* field = route->AddChildView(std::make_unique<views::Textfield>());
        field->SetPlaceholderText(u"Your Hub’s address and port, like 192.168.0.10:59730");
        field->GetViewAccessibility().SetName(u"Alternate Hub route");
        // The page is rebuilt whenever the join changes (every pull of an unreachable Hub does): what was typed is kept, so it is still there when Verify route is pressed.
        field->SetText(join_route_text_);
        join_route_.SetView(field);
        join_route_changed_ = field->AddTextChangedCallback(base::BindRepeating(&SettingsView::RememberHubRoute, weak_.GetWeakPtr()));
        route->SetFlexView(field);
        auto* verify = route->AddChildView(std::make_unique<views::LabelButton>(
            base::BindRepeating(&SettingsView::VerifyHubRoute, weak_.GetWeakPtr()), u"Verify route"));
        StyleButton(verify);
        verify->GetViewAccessibility().SetName(u"Verify route");
        // What the check said, in words (never the code): nothing is shown for a Hub that answered, its address is the row above.
        if (!state.route_error.empty()) {
          Note(card, state.route_error == "NO_PRIVATE_ROUTE" ? u"That is not an address on your network. Type it like 192.168.0.10:59730."
                                                             : u"Nothing at that address answered as your Hub. Check the address and the port.");
        }
      }
      if (qa) action(u"Pending commands: " + base::NumberToString16(state.pending), u"Sync now", &DesktopSyncJoin::SyncNow);
      MacSyncRows(card);  // (the QA enrollment shows the rows too, so that they can be looked at)
      if (!qa) HubMoveRows(card);  // the row that makes this computer the Hub (issue #274)
      vpn_card_mode_ = VpnCardMode::kJoined;  // (shown as its own card after this one: VpnCard)
      if (state.phase == "blocked") Note(card, u"Sync is paused at a journal entry. Check for a compatible browser update.");
      if (state.phase == "bootstrap") Note(card, u"Waiting for the first Hub snapshot.");
      if (qa && state.phase == "selectProfile") {
        if (EmptyProfileForJoin()) {
          Note(card, u"Choose the Hub Profile to preview in this empty local Profile.");
          for (const auto& profile : state.profiles) {
            Action(card, base::UTF8ToUTF16(profile.name + " (" + profile.id + ")"), u"Preview Profile",
                   base::BindRepeating(&SettingsView::BindJoinProfile, weak_.GetWeakPtr(), profile.id));
          }
          if (state.profiles.empty()) Note(card, u"Create a Profile and Space on the Hub, then sync again.");
          if (state.profiles_truncated) Note(card, u"Showing the first 64 Hub Profiles.");
        } else {
          Note(card, u"Choose an empty local Profile to preview the Hub.");
        }
      }
      if (qa && (state.phase == "projectProfile" || state.phase == "ready")) {
        const auto local = phone_sync::ProfileSyncIdOf(ProfilePrefs());
        if (!local.empty() && local == state.local_profile) {
          Label(card, u"Hub Profile preview · revision " + base::NumberToString16(state.cursor));
          for (const auto& node : state.nodes) {
            Note(card, base::UTF8ToUTF16(node.type + " · " + node.label));
          }
          if (state.nodes_truncated) Note(card, u"The preview is limited to 256 entries.");
          else if (qa && state.cursor >= 0 && state.cursor != state.applied_cursor) {
            Action(card, u"Use this revision for QA edits.", u"Confirm preview",
                   base::BindRepeating(&DesktopSyncJoin::ConfirmQaProjection, base::Unretained(join), local, state.cursor));
          } else if (qa && state.cursor >= 0) {
            Action(card, u"Add a synthetic pin to this Hub Profile’s Favorites.", u"Queue test Favorite",
                   base::BindRepeating([](std::string profile) {
                     DesktopSyncJoin::Get()->CaptureQaPin(profile, base::Uuid::GenerateRandomV4().AsLowercaseString());
                   }, local));
          }
          if (state.capture_state == "noEffect")
            Note(card, u"The latest test pin is absent from this Profile’s confirmed Favorites.");
          else if (!state.capture_state.empty())
            Note(card, u"Test Favorite: " + base::UTF8ToUTF16(state.capture_state));
        } else {
          Note(card, u"Open the local Profile bound to this Hub.");
        }
      }
      if (state.phase == "profileMissing") Note(card, u"Restore the selected Profile on the Hub to resume the preview.");
    }
    if (qa) action(u"Keep the relationship on this Mac.", u"Pause connection", &DesktopSyncJoin::Disconnect);
  }
#endif
#if BUILDFLAG(IS_MAC)
  // A computer has the library and this Mac cannot reach it yet (hosted_follow.h): the one sentence for that, with Try Again, in place of what would be said about the old place.
  bool FollowWaitingRow(views::View* card) {
    if (!follow_subscription_) {
      follow_subscription_ = HostedFollow::Get()->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    const HostedFollow::View& follow = HostedFollow::Get()->view();
    if (!follow.waiting) return false;
    Action(card, base::UTF8ToUTF16(hosted_follow::WaitingText(follow.computer)), base::UTF8ToUTF16(std::string(hosted_follow::kTryAgainText)),
           base::BindRepeating([] { HostedFollow::Get()->Asked(); }));
    return true;
  }
  // The account and the library a Recovery Kit belongs to, "" when there is none. A code that was shown is never shown, copied or saved for another.
  std::string HostedKitOwner() const {
    auto* account = SyncAccount();
    const std::string vault = DesktopSyncJoin::Get()->view().vault;
    return account && !account->AccountId().empty() && !vault.empty() ? account->AccountId() + "/" + vault : std::string();
  }
  bool HostedKitShown() const { return !hosted_kit_.empty() && hosted_kit_of_ == HostedKitOwner(); }
  void ForgetHostedKit() {
    hosted_kit_.clear();
    hosted_kit_note_.clear();
    hosted_kit_of_.clear();
  }
  // The Recovery Kit made with the vault: offered, never asked for (nothing waits for it). Shown only after a click, with its code, a copy, a file and "I’ve Saved It".
  void HostedKitRows(views::View* card, cloud::CloudAccount* hosted) {
    if (!hosted->HostedKitWaiting()) {
      ForgetHostedKit();
      return;
    }
    if (hosted_kit_of_ != HostedKitOwner()) ForgetHostedKit();  // (another account's, or another library's)
    if (hosted_kit_.empty()) {
      Action(card, u"Save a Recovery Kit (optional)", u"Show",
             base::BindRepeating([](base::WeakPtr<SettingsView> self) {
               auto* account = self ? self->SyncAccount() : nullptr;
               if (!account) return;
               account->ReadHostedKit(base::BindOnce([](base::WeakPtr<SettingsView> self, std::string owner, std::string code) {
                 if (!self || owner.empty() || self->HostedKitOwner() != owner) return;
                 self->hosted_kit_of_ = owner;
                 self->hosted_kit_ = std::move(code);
                 self->hosted_kit_note_ = self->hosted_kit_.empty() ? u"The Recovery Kit isn’t available right now. Try again in a moment." : u"";
                 self->QueueSelect(kPageAccount);
               }, self, self->HostedKitOwner()));
             }, weak_.GetWeakPtr()));
      Label(card, hosted_kit_note_.empty() ? u"Only your devices can open your library. A Recovery Kit brings it back if you ever lose all of them." : hosted_kit_note_, true);
      return;
    }
    auto* code = Label(card, base::UTF8ToUTF16(hosted_kit_));
    code->SetSelectable(true);
    code->GetViewAccessibility().SetName(u"Recovery Kit");
    Label(card, hosted_kit_note_.empty() ? u"Keep it somewhere safe, such as a password manager. Anyone who has it can open your library." : hosted_kit_note_, true);
    auto* row = Row(card, u"");
    auto add = [&](const std::u16string& text, base::RepeatingClosure action) {
      auto* button = row->AddChildView(std::make_unique<views::LabelButton>(std::move(action), text));
      StyleButton(button);
      button->GetViewAccessibility().SetName(text);
    };
    add(u"Copy", base::BindRepeating([](base::WeakPtr<SettingsView> self) {
      if (!self || !self->HostedKitShown()) return;
      {
        ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
        writer.MarkAsConfidential();
        writer.WriteText(base::UTF8ToUTF16(self->hosted_kit_));
      }
      self->hosted_kit_note_ = u"Recovery Kit copied.";
      self->QueueSelect(kPageAccount);
    }, weak_.GetWeakPtr()));
    add(u"Save File…", base::BindRepeating([](base::WeakPtr<SettingsView> self) {
      if (!self || !self->browser_ || !self->GetWidget()) return;
      phone_sync::SaveRecoveryKitFile(self->browser_->GetTabStripModel()->GetActiveWebContents(), self->GetWidget()->GetNativeWindow(),
          base::BindRepeating([](base::WeakPtr<SettingsView> self) { return self && self->HostedKitShown() ? self->hosted_kit_ : std::string(); }, self),
          base::BindOnce([](base::WeakPtr<SettingsView> self) { return self && self->section_ == kPageAccount && self->HostedKitShown(); }, self),
          base::BindOnce([](base::WeakPtr<SettingsView> self, std::string owner, phone_sync::KitFileResult result) {
            if (!self || !self->HostedKitShown() || self->hosted_kit_of_ != owner || result == phone_sync::KitFileResult::kCancelled) return;
            self->hosted_kit_note_ = result == phone_sync::KitFileResult::kSaved ? u"Recovery Kit file saved." : u"Couldn’t save the Recovery Kit file. Try again.";
            self->QueueSelect(kPageAccount);
          }, self, self->hosted_kit_of_));
    }, weak_.GetWeakPtr()));
    add(u"I’ve Saved It", base::BindRepeating([](base::WeakPtr<SettingsView> self) {
      auto* account = self && self->HostedKitShown() ? self->SyncAccount() : nullptr;
      if (!account) return;
      account->ConfirmHostedKit(base::BindOnce([](base::WeakPtr<SettingsView> self, bool saved) {
        if (!self) return;
        if (saved) self->hosted_kit_.clear();
        self->hosted_kit_note_ = saved ? u"" : u"That didn’t work just now. Try again in a moment.";
        self->QueueSelect(kPageAccount);
      }, self));
    }, weak_.GetWeakPtr()));
    add(u"Hide", base::BindRepeating([](base::WeakPtr<SettingsView> self) {
      if (!self) return;
      self->ForgetHostedKit();
      self->QueueSelect(kPageAccount);
    }, weak_.GetWeakPtr()));
  }
  // Settings > Account on a Mac that syncs through Crescent Cloud: how it stands and what stopped it.
  void HostedCard(views::View* card, cloud::CloudAccount* hosted) {
    auto* join = DesktopSyncJoin::Get();
    if (!join_subscription_) {
      join_subscription_ = join->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view) {
        if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    const auto replica = join->view();
    const std::string problem = hosted->HostedProblem();
    if (!problem.empty()) Note(card, base::UTF8ToUTF16(cloud::HostedProblemText(problem)));
    const bool waiting = FollowWaitingRow(card);
    if (hosted->HostedJoinWaiting() && !hosted->ReplicaJoined()) {
      if (problem.empty()) Note(card, u"Joining. Open Crescent Browser on a computer that is already on your plan, and it lets this Mac in by itself. If it has an older version of Crescent, update it first.");
    } else if (hosted->ReplicaJoined()) {
      if (problem.empty() && !waiting) {
        Note(card, replica.reach == DesktopSyncJoin::View::Reach::kSilent ||
                           crescent::mac_sync::MacSync::Get()->view().phase == crescent::mac_sync::View::Phase::kHubSilent
                       ? u"Crescent Cloud is unreachable. This Mac keeps its edits and retries."
                       : u"Your encrypted library syncs over the internet.");
      }
      MacSyncRows(card);
      if (hosted->MayAddHostedProfile(browser_->GetProfile())) {
        if (!hosted_profile_status_.empty()) Note(card, hosted_profile_status_);
        Action(card, u"Sync this Profile’s Spaces, folders, pins and Today tabs", u"Sync this Profile",
               base::BindRepeating([](base::WeakPtr<SettingsView> self) {
                 if (!self) return;
                 auto* account = self->SyncAccount();
                 if (!account) return;
                 account->AddHostedProfile(self->browser_->GetProfile(),
                     base::BindOnce([](base::WeakPtr<SettingsView> self, std::string result) {
                       if (!self) return;
                       self->hosted_profile_status_ = result == "profileQueued"
                           ? u"Profile setup is queued. Try again when Crescent Cloud is reachable."
                           : result == "profileLinked" ? u"This Profile is linked."
                           : result == "profileConflict" ? u"This Profile already has a saved connection."
                           : u"Crescent Cloud couldn’t link this Profile. Try again.";
                       self->QueueSelect(kPageAccount);
                     }, self));
               }, weak_.GetWeakPtr()));
      }
    } else if (problem.empty()) {
      Note(card, u"Waiting for the first Crescent Cloud sync.");
    }
    if (const std::u16string joined = hosted->HostedJoinedNote(); !joined.empty()) {
      Action(card, joined, u"Dismiss", base::BindRepeating([](base::WeakPtr<SettingsView> self) {
               if (self) {
                 if (auto* account = self->SyncAccount()) account->DismissHostedJoinedNote();
               }
             }, weak_.GetWeakPtr()));
    }
    HostedKitRows(card, hosted);
    Action(card, u"Check Crescent Cloud and connected devices", u"Check now",
           base::BindRepeating([](base::WeakPtr<SettingsView> self) {
             if (self) {
               if (auto* account = self->SyncAccount()) account->CheckSetupNow();
             }
           }, weak_.GetWeakPtr()));
  }
#endif
  // Whether the Phone sync card offers Turn Off. Not on a Mac that hosts an account's Hub: the Hub is every device's source of truth, and turning it off stops it for all of them (owner decision
  // 2026-12-06, mac_sync_policy.h: OffersTurnOff). A Mac with no account's Hub on it (phone sync turned on by hand, nobody signed in) keeps it.
  bool OffersPhoneSyncTurnOff() const {
    bool hosts_hub_here = false;
#if BUILDFLAG(IS_MAC)
    if (auto* account = SyncAccount()) hosts_hub_here = account->HostsHubHere();
#else
    if (auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile())) hosts_hub_here = account->HostsHubHere();
#endif
    auto* local_state = g_browser_process->local_state();
    return crescent::mac_sync::OffersTurnOff(hosts_hub_here, local_state && !local_state->GetString(kHubOwnerPref).empty());
  }
  // Settings > Crescent: phone sync (crescent/phone_sync.h). Off until turned on; the Hub then listens for the person's own phone on this network, and a phone is paired by a
  // code that is shown here and checked by a number both screens show.
  void PhoneSyncCard() {
    if (browser_->GetProfile()->IsOffTheRecord() || browser_->GetProfile()->IsGuestSession()) {
      Label(Card(), u"Phone sync isn’t available in private and Guest windows.", true);
      return;
    }
#if BUILDFLAG(IS_MAC)
    auto* account = cloud::CloudAccount::ForProfile(browser_->GetProfile());
    {
      auto* hosted = SyncAccount();
      if (hosted && hosted->UsesHostedSync()) {
        Header(u"Crescent Cloud");
        HostedCard(Card(), hosted);
        return;
      }
      if (account && account->MayChooseHostedSync()) {
        Header(u"Crescent Cloud");
        Action(Card(), u"Sync your encrypted library from anywhere", u"Open setup",
               base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
                 if (browser) ShowCrescentWelcome(browser.get());
               }, browser_));
      }
      crescent::mac_sync::SyncCardFacts facts;
      facts.qa = DesktopSyncJoin::QaEnabled();
      // This Mac's sync belongs to the account's own Profile: a window of another Profile of this Mac (an added one) has the same answers.
      auto* sync_account = SyncAccount();
      facts.has_account_replica = sync_account && sync_account->HasAccountReplica();
      facts.profile_linked_here = crescent::mac_sync::MacSync::Get()->IsLinkedProfile(browser_->GetProfile());
      facts.replica_revoked = sync_account && sync_account->HasRevokedReplica();
      if (crescent::mac_sync::ShowsJoinedMacCard(facts)) {
        Header(facts.qa ? u"Join a personal Hub (QA)" : u"Your personal Hub");
        JoinHubCard(Card());
        return;
      }
    }
#endif
    auto* sync = phone_sync::PhoneSync::Get();
    // Macs that joined this Hub are listed beside the phones, so the card says so.
    Header(phone_sync::SyncCardTitle(sync->view().phones));
    auto* card = Card();
    if (!phone_sync_subscription_) {
      phone_sync_subscription_ = sync->Subscribe(base::BindRepeating(
          [](base::WeakPtr<SettingsView> view) {
            if (view && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
          },
          weak_.GetWeakPtr()));
      sync->Refresh();  // what changed while Settings was closed: a phone, the responder's answer
    }
    const phone_sync::View state = sync->view();
    auto call = [&](void (phone_sync::PhoneSync::*method)()) {
      return base::BindRepeating([](void (phone_sync::PhoneSync::*method)()) { (phone_sync::PhoneSync::Get()->*method)(); }, method);
    };
    auto buttons = [&](std::vector<std::pair<std::u16string, base::RepeatingClosure>> items) {
      auto* row = Row(card, u"");
      for (auto& [text, action] : items) {
        auto* button = row->AddChildView(std::make_unique<views::LabelButton>(std::move(action), text));
        StyleButton(button);
        button->GetViewAccessibility().SetName(text);
      }
    };
    auto copy = [](std::string text) {
      return base::BindRepeating([](std::string text) { ui::ScopedClipboardWriter(ui::ClipboardBuffer::kCopyPaste).WriteText(base::UTF8ToUTF16(text)); }, std::move(text));
    };
    // What must be told stays until it is dismissed, whatever the card says meanwhile (a delete that went on with phone sync behind).
    if (!state.notice.empty()) {
      Action(card, state.notice, u"Dismiss", call(&phone_sync::PhoneSync::DismissNotice));  // one row, as on a joined Mac (a label with a row of buttons under it left an empty line)
    }
    using Kind = phone_sync::View::Kind;
    std::u16string footnote;  // what the card is about, under it
    switch (state.kind) {
      case Kind::kOff:
        footnote = u"Keep your Spaces, folders and pinned pages in step with the Crescent app on your phone. Your devices talk to each other on your own network, end to end encrypted, and nothing runs until you turn this on. A phone signed in to the same Crescent account joins by itself: only its one-time pairing code passes through Crescent's account service.";
        if (!state.message.empty()) Note(card, state.message);
#if BUILDFLAG(IS_MAC)
        if (account && account->View().kind != cloud::AccountView::Kind::kSignedOut) {
          Action(card, u"Set up sync for your account", u"Open sync setup",
                 base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
                   if (browser) ShowCrescentWelcome(browser.get());
                 }, browser_));
          break;
        }
#endif
        Action(card, u"Off", u"Turn On", call(&phone_sync::PhoneSync::TurnOn));
        break;
      case Kind::kStarting:
        Label(card, u"Starting…", true);
        break;
      case Kind::kError:
        if (state.error == "CLIENT_DIRECTORY") {
          // This Mac holds a pairing with a Hub on another Mac but is not signed in to that account (it signed out, or the Hub Mac signed it out): it cannot host, and it syncs
          // again when that account signs in (owner decision 2026-12-06). Never the old "Reopen it in client mode", which no one can act on.
          Label(card, u"This Mac is connected to a Hub on another Mac, so it doesn’t host phone sync. Sign in with that Hub’s account to sync again.", true);
          break;
        }
        Note(card, phone_sync::ErrorText(state.error));
        if (!state.message.empty()) Note(card, state.message);
        if (OffersPhoneSyncTurnOff()) buttons({{u"Try Again", call(&phone_sync::PhoneSync::TurnOn)}, {u"Turn Off", call(&phone_sync::PhoneSync::TurnOff)}});
        else buttons({{u"Try Again", call(&phone_sync::PhoneSync::TurnOn)}});  // an account's Hub has no Turn Off (mac_sync_policy.h: OffersTurnOff)
        break;
      case Kind::kOn:
        PhoneSyncOn(card, state, buttons, copy, call);
        break;
    }
    if (!footnote.empty()) Label(body_, footnote, true);
  }
  template <typename Buttons, typename Copy, typename Call>
  void PhoneSyncOn(views::View* card, const phone_sync::View& state, Buttons& buttons, Copy& copy, Call& call) {
    auto* sync = phone_sync::PhoneSync::Get();
    if (!state.kit.empty()) {
      // The Recovery Kit is the only way back after losing every device, so nothing else is offered until the person says they have it.
      auto* kit_header = Row(card, u"Save your Recovery Kit");
      Label(card, u"This is the only way to get your sync back if you lose every device. It is shown once: copy it somewhere safe, such as a password manager. Anyone who has it can restore your sync, so keep it private.", true);
      auto* code = Label(card, base::UTF8ToUTF16(state.kit), false);
      code->SetSelectable(true);
      code->SetFontList(code->font_list().DeriveWithSizeDelta(1));
      code->GetViewAccessibility().SetName(u"Recovery Kit");
      if (!state.message.empty()) Label(card, state.message, true);  // why "I've Saved It" did not take, if it did not
      auto* download = kit_header->AddChildView(std::make_unique<views::ImageButton>(base::BindRepeating(
          [](base::WeakPtr<SettingsView> self) {
            if (!self || !self->browser_ || !self->GetWidget()) return;
            phone_sync::SaveRecoveryKitFile(self->browser_->GetTabStripModel()->GetActiveWebContents(),
                self->GetWidget()->GetNativeWindow(),
                base::BindOnce([](base::WeakPtr<SettingsView> self) { return self && self->section_ == kPageAccount; }, self),
                base::BindOnce([](phone_sync::KitFileResult result) {
                  if (result != phone_sync::KitFileResult::kCancelled)
                    phone_sync::PhoneSync::Get()->Tell(result == phone_sync::KitFileResult::kSaved
                        ? u"Recovery Kit file saved." : u"Couldn’t save the Recovery Kit file. Try again.");
                }));
          }, weak_.GetWeakPtr())));
      download->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(vector_icons::kDownloadIcon, kText, 18));
      download->SetPreferredSize(gfx::Size(32, 32));
      download->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
      download->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
      download->GetViewAccessibility().SetName(u"Download Recovery Kit");
      download->SetTooltipText(u"Download Recovery Kit");
      if (OffersPhoneSyncTurnOff()) buttons({{u"Copy Recovery Kit", copy(state.kit)}, {u"I’ve Saved It", call(&phone_sync::PhoneSync::ConfirmKit)}, {u"Turn Off", call(&phone_sync::PhoneSync::TurnOff)}});
      else buttons({{u"Copy Recovery Kit", copy(state.kit)}, {u"I’ve Saved It", call(&phone_sync::PhoneSync::ConfirmKit)}});
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (HubMoveHubRows(card, /*account_hub=*/!OffersPhoneSyncTurnOff())) return;  // while a device moves this Hub, nothing else of the card is offered
#endif
    Label(card, u"On. Listening for your phone on this network" + std::u16string(state.advertising ? u", visible to the Crescent app over Bonjour." : u"."), false);
    if (!state.advertising && state.bonjour_error != 0) Label(card, phone_sync::BonjourNote(state.bonjour_error), true);
    if (!state.message.empty()) Label(card, state.message, true);
    if (!state.request) {
      Label(card, u"Your Spaces, folders and pins stay in step with your paired phones. Split views stay on this computer. A Space deleted on another Mac is deleted here too, and its pages go to the Archive.", true);
    }
    ShareRows(card);
    if (state.request) {
      const phone_sync::Request& request = *state.request;
      Label(card, base::UTF8ToUTF16(request.name.empty() ? std::string("A phone") : request.name) + u" (" + phone_sync::PlatformName(request.platform) + u") wants to join.", false);
      Label(card, u"Check that its screen shows this number. If it doesn’t, don’t allow it:", true);
      auto* number = Label(card, base::UTF8ToUTF16(request.check_number), false);
      number->SetFontList(number->font_list().DeriveWithSizeDelta(12).DeriveWithWeight(gfx::Font::Weight::BOLD));
      number->SetSelectable(true);
      number->GetViewAccessibility().SetName(u"Check number " + base::UTF8ToUTF16(request.check_number));
      buttons({{u"Allow", base::BindRepeating([] { phone_sync::PhoneSync::Get()->Approve(); })}, {u"Don’t Allow", base::BindRepeating([] { phone_sync::PhoneSync::Get()->Deny(); })}});
    } else if (phone_sync::PhoneSync::Get()->AnyTurnedAway()) {
      // (The window that asks does not come back by itself for a device that was turned away: this is the way to change one’s mind.)
      Action(card, u"A device was turned away and can’t ask again for now.", u"Let It Ask Again", base::BindRepeating([] { phone_sync::PhoneSync::Get()->LetTurnedAwayAsk(); }));
    }
    // Phones pair only through the same Crescent account (owner decision 2026-12-02): there is no code to show here.
    Note(card, u"To add a phone, sign in to Crescent on it with this account. It connects on the same Wi‑Fi, or over your VPN when you’re away.");
    // Two devices with the same name are told apart by a number ("iPhone", "iPhone (2)"), never by a piece of an id.
    const std::vector<std::u16string> device_titles = phone_sync::DeviceTitles(state.phones);
    for (size_t i = 0; i < state.phones.size(); ++i) {
      Action(card, device_titles[i], u"Remove",
             base::BindRepeating([](std::string id) { phone_sync::PhoneSync::Get()->Revoke(id); }, state.phones[i].id));
    }
    for (const std::string& line : state.unplaced) Note(card, base::UTF8ToUTF16(line));  // syncing, but not getting everything: never silent
    HeldRows(card, state.held, "a phone or another Mac",
             base::BindRepeating([](mass_removal::Held shown, bool remove) { phone_sync::PhoneSync::Get()->AnswerHeld(std::move(shown), remove); }));
    vpn_card_mode_ = VpnCardMode::kHost;  // (shown as its own card after this one: VpnCard)
    // The Hub of an account has no Turn Off: it is where every Mac and phone of the account syncs (owner decision 2026-12-06). The row is only a status then.
    if (OffersPhoneSyncTurnOff()) Action(card, u"Phone sync is on", u"Turn Off", call(&phone_sync::PhoneSync::TurnOff));
    else Note(card, u"Phone sync is on");
    (void)sync;
  }
  // The names of the VPN providers of crescent/hub_routes.h, and the one-line summary of the route (without a title: the card says "Away from home").
  static std::u16string VpnProviderName(const std::string& id) {
    if (id == "tailscale") return u"Tailscale";
    if (id == "zerotier") return u"ZeroTier";
    if (id == "wireguard") return u"WireGuard";
    if (id == "warp") return u"Cloudflare WARP";
    if (id == "netbird") return u"NetBird";
    if (id == "other") return u"another VPN";
    return std::u16string();
  }
  // Why a check on the Hub Mac found no route, as the end of a summary line (empty for an answer that is not a failure).
  static std::u16string VpnHostReason(const std::string& detail) {
    return detail == "hubOff" ? u" · the Hub is not running" : detail == "noAddress" ? u" · this Mac is not on it yet" : detail == "notListening" ? u" · the Hub does not answer there"
           : detail == "wrongDevice" ? u" · another device answered" : detail == "badAddress" ? u" · that address is not usable" : u"";
  }
  // The short name a provider's tile carries.
  static std::u16string VpnTileName(const std::string& id) {
    if (id == "tailscale") return u"Tailscale";
    if (id == "zerotier") return u"ZeroTier";
    if (id == "netbird") return u"NetBird";
    if (id == "warp") return u"WARP";
    if (id == "wireguard") return u"WireGuard";
    return u"Other";
  }
  static std::u16string VpnSummary(const base::DictValue& state, bool host) {
    const auto* vpn = state.FindDict("vpn");
    if (!vpn) return host ? u"Not set up" : u"Checking…";
    const std::string* provider = vpn->FindString("provider");
    const std::string* address = vpn->FindString("address");
    const std::string* pill = vpn->FindString("pill");
    const std::string* detail = vpn->FindString("detail");
    const std::u16string name = provider ? VpnProviderName(*provider) : std::u16string();
    if (!host && !vpn->FindBool("saved").value_or(false)) return u"Your Hub Mac has not set up a VPN route yet.";
    if (host && !vpn->FindBool("saved").value_or(false) && !name.empty() && detail && *detail != "none") return name + VpnHostReason(*detail);
    if (name.empty()) return u"Not set up";
    std::u16string text = name;
    if (address) text += u" · " + base::UTF8ToUTF16(*address);
    if (pill) text += *pill == "ready" ? u" · Ready" : *pill == "checking" ? u" · Checking…" : *pill == "unreachable" ? u" · Unreachable"
                                                                                                                 : *pill == "silent" ? (host ? u" · Not running" : u" · Not answering") : u" · Set up";
    if (!host && detail && *detail == "notOnVpn") text += u" (this Mac is not on it)";
    else if (!host && detail && *detail == "hubNoAnswer") text += u" (the Hub Mac did not answer)";
    else if (!host && detail && *detail == "wentQuiet") text += u" (the Hub Mac did not answer just now)";
    else if (!host && detail && *detail == "wrongDevice") text += u" (not your Hub, not used)";
    return text;
  }
  // The latest answer about the SAVED route (vpn::Describe with no provider): the header and the logo always show it, never a provider that was only checked.
  void OnVpnState(base::DictValue state) {
    vpn_state_ = std::move(state);
    vpn_busy_ = false;
    // A joined Mac that is already on the VPN its Hub offers checks that route by itself, once per window, instead of waiting for Check connection
    // (an unchecked route only: an answer already given stays until the button). Never once the person turned the route off, on this computer, in this
    // window or before (`declined`, hub_routes.h). The Hub Mac's saved route was checked when it was saved.
    const std::string* role = vpn_state_.FindString("role");
    const auto* vpn = vpn_state_.FindDict("vpn");
    const std::string* detail = vpn ? vpn->FindString("detail") : nullptr;
    const std::string* pill = vpn ? vpn->FindString("pill") : nullptr;
    // Exactly "none" and "setUp": "checking" with no detail is a probe under way or a route verified earlier, not an unchecked one, and a reply missing either says nothing.
    if (!vpn_auto_checked_ && role && *role == "client" && vpn && vpn->FindBool("saved").value_or(false) &&
        !vpn->FindBool("declined").value_or(false) && vpn->FindBool("onVpn").value_or(false) && vpn->FindString("address") &&
        detail && *detail == "none" && pill && *pill == "setUp") {
      vpn_auto_checked_ = true;
      CheckVpn(std::string(), /*turn_on=*/false);
      return;
    }
    QueueSelect(kPageAccount);
  }
  // The answer to a check of one provider on the Hub Mac: kept for the detail row of that provider, then the saved route is asked for again, so a switch
  // that worked shows in the header. The Hub Mac stays busy until that answer comes.
  void OnVpnChecked(base::DictValue state) {
    vpn_check_state_ = std::move(state);
    vpn::Describe("", base::BindOnce(&SettingsView::OnVpnState, weak_.GetWeakPtr()));
  }
  void CheckVpn(std::string provider, bool turn_on) {
    if (vpn_busy_) return;
    vpn_busy_ = true;
    std::string typed;
    if (auto* field = static_cast<views::Textfield*>(vpn_address_.view())) typed = base::UTF16ToUTF8(field->GetText());
    // (A joined Mac passes no provider: it checks the route its Hub offers, and the answer is the route.)
    if (provider.empty()) {
      vpn::Check(provider, typed, turn_on, base::BindOnce(&SettingsView::OnVpnState, weak_.GetWeakPtr()));
    } else {
      vpn_check_provider_ = provider;
      vpn::Check(provider, typed, turn_on, base::BindOnce(&SettingsView::OnVpnChecked, weak_.GetWeakPtr()));
    }
    QueueSelect(kPageAccount);
  }
  void TurnVpnOff() {
    if (vpn_busy_) return;
    vpn_busy_ = true;
    // Turned off by the person: this window never checks it again by itself (the Hub's offer is still there), and on a joined Mac neither does any later
    // window or Welcome (vpn::TurnOff records it: `declined`).
    vpn_auto_checked_ = true;
    vpn_selected_.clear();
    vpn_check_state_.clear();
    vpn::TurnOff(base::BindOnce(&SettingsView::OnVpnState, weak_.GetWeakPtr()));
  }
  // A tile only selects: the route changes when the detail row's button is pressed and the Hub answers there.
  void SelectVpnProvider(std::string provider) {
    if (vpn_busy_) return;
    vpn_selected_ = std::move(provider);
    vpn_check_state_.clear();
    QueueSelect(kPageAccount);
  }
  void ToggleVpnOptions() {
    vpn_expanded_ = !vpn_expanded_;
    // Closing the options drops a provider chosen but not switched to, so the ring goes back to the route in use.
    if (!vpn_expanded_) {
      vpn_selected_.clear();
      vpn_check_state_.clear();
    }
    QueueSelect(kPageAccount);
  }
  // Settings > Account > Away from home: the optional VPN route for reaching the Hub away from home (crescent/hub_routes.h), in its own card under the
  // phone-sync one. Folded to one line (the provider's logo, what the saved route is now, and a button that opens it); open, the Hub Mac has one tile
  // per provider, a row for the chosen one (check it, or switch to it) and a button to turn the route off, and a Mac that joined has a button to check
  // the route and to turn it off. The Welcome screen's Hub and connecting steps have the full guide.
  void VpnCard() {
    if (vpn_card_mode_ == VpnCardMode::kNone) return;
    const bool host = vpn_card_mode_ == VpnCardMode::kHost;
    vpn_card_mode_ = VpnCardMode::kNone;
    // The route is asked for again when this computer changed between being the Hub and a joined computer (a move of the Hub, issue #274): the answer of the other role
    // named the old Hub's address on both computers until the window was closed (found on two real Macs, 2026-12-08).
    if (vpn_requested_ && vpn_requested_as_host_ != host) {
      vpn_requested_ = false;
      vpn_state_ = base::DictValue();
    }
    if (!vpn_requested_) {
      vpn_requested_ = true;
      vpn_requested_as_host_ = host;
      vpn::Describe("", base::BindOnce(&SettingsView::OnVpnState, weak_.GetWeakPtr()));
    }
    const auto* vpn = vpn_state_.FindDict("vpn");
    const bool saved = vpn && vpn->FindBool("saved").value_or(false);
    const bool declined = vpn && vpn->FindBool("declined").value_or(false);
    const std::string* provider_id = vpn ? vpn->FindString("provider") : nullptr;
    // The provider of the saved route: what the header shows and what "in use" means.
    const std::string current = saved && provider_id ? *provider_id : std::string();
    auto* card = Card();
    auto style = [](views::LabelButton* button) { StyleButton(button); };
    // The one folded line: the provider's logo, "Away from home" with the route's summary under it, and the button that opens the options.
    auto* header = Row(card, u"Away from home");
    header->AddChip(MakeVpnLogoChip(host ? current : (provider_id ? *provider_id : std::string()), 28, 20));
    Label(card, vpn_busy_ ? u"Checking…" : VpnSummary(vpn_state_, host), true);
    auto* toggle = header->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SettingsView::ToggleVpnOptions, weak_.GetWeakPtr()), vpn_expanded_ ? u"Hide options" : u"Show options"));
    style(toggle);
    toggle->GetViewAccessibility().SetName(vpn_expanded_ ? u"Hide Away from home options" : u"Show Away from home options");
    if (vpn_expanded_) toggle->GetViewAccessibility().SetIsExpanded();
    else toggle->GetViewAccessibility().SetIsCollapsed();
    if (!vpn_expanded_) return;
    if (host) {
      Row(card, u"Choose the VPN your Macs share. Crescent checks that your Hub answers there.")->title()->SetEnabledColor(kMuted);
      auto* tiles = Item(card);
      const std::string& chosen = vpn_selected_.empty() ? current : vpn_selected_;
      for (const char* provider : {"tailscale", "zerotier", "netbird", "warp", "wireguard", "other"}) {
        const std::string id = provider;
        auto* tile = tiles->AddChildView(std::make_unique<VpnProviderTile>(
            base::BindRepeating(&SettingsView::SelectVpnProvider, weak_.GetWeakPtr(), id), id, VpnTileName(id), id == chosen));
        tile->SetEnabled(!vpn_busy_);
      }
      // One row for the chosen tile. It says what is true now, and its button is the only thing that checks the Hub or changes the route.
      std::u16string note;
      std::u16string button_text;
      if (chosen.empty()) {
        note = u"Choose a VPN above.";
      } else if (vpn_busy_) {
        note = u"Checking…";
      } else if (chosen == current) {
        // The saved summary without the provider's name: it is the tile's ring and the header already.
        note = VpnSummary(vpn_state_, true);
        const std::u16string prefix = VpnProviderName(current) + u" · ";
        if (note.starts_with(prefix)) note.erase(0, prefix.size());
        note = u"In use · " + note;
        button_text = declined ? u"Turn on" : u"Check again";
      } else {
        const std::u16string name = VpnTileName(chosen);
        const auto* failed = vpn_check_provider_ == chosen ? vpn_check_state_.FindDict("vpn") : nullptr;
        const std::string* failed_detail = failed ? failed->FindString("detail") : nullptr;
        const std::u16string reason = failed_detail ? VpnHostReason(*failed_detail) : std::u16string();
        if (!reason.empty()) note = name + reason;
        else if (saved) note = u"Your Macs keep using " + VpnProviderName(current) + u" until " + name + u" answers.";
        else note = u"Set up " + name + u" on this Mac, then press Use " + name + u".";
        button_text = (saved ? u"Switch to " : u"Use ") + name;
      }
      // WireGuard and another VPN also need this Mac's address: their sentence gets a line of its own, and the field takes the row's width next to the button.
      const bool typed = !vpn_busy_ && (chosen == "wireguard" || chosen == "other");
      if (typed) Row(card, note)->title()->SetEnabledColor(kMuted);
      auto* detail = Item(card);
      if (!typed) detail->SetFlexView(Label(detail, note, true));
      if (typed) {
        auto* field = detail->AddChildView(std::make_unique<views::Textfield>());
        detail->SetFlexView(field);
        field->SetPlaceholderText(chosen == "wireguard" ? u"This Mac’s address on WireGuard" : u"This Mac’s address on your VPN");
        field->GetViewAccessibility().SetName(u"This Mac’s address on your VPN");
        vpn_address_.SetView(field);
      }
      if (!button_text.empty()) {
        auto* check = detail->AddChildView(std::make_unique<views::LabelButton>(
            base::BindRepeating(&SettingsView::CheckVpn, weak_.GetWeakPtr(), chosen, /*turn_on=*/declined || chosen != current), button_text));
        style(check);
        check->GetViewAccessibility().SetName(button_text);
      }
    } else if (!vpn_busy_) {
      Action(card, u"Your Hub Mac’s VPN address, contacted from this Mac", declined ? u"Turn on" : u"Check connection",
             base::BindRepeating(&SettingsView::CheckVpn, weak_.GetWeakPtr(), std::string(), /*turn_on=*/declined));
    }
    if (!vpn_busy_ && (saved || (!host && vpn && vpn->FindString("pill") && *vpn->FindString("pill") == "ready")))
      Action(card, u"Stop using the VPN route", u"Turn off", base::BindRepeating(&SettingsView::TurnVpnOff, weak_.GetWeakPtr()));
  }
  // Open tabs (docs/device-open-tabs.md): on unless the person turns it off here. Private windows, Little Crescent and pages that are not on the web are never shared.
  // One choice and one name for the computer, whichever of a Hub and a joined computer it is (phone_sync::ShareStore, the file Crescent Share/share.json beside the sync data, which a move of the Hub never
  // touches). It is not on the macOS-only join, so the rows are the same on every platform. Nothing here can be changed before the choice has been read, and a choice that could not be saved says so.
  void ShareRows(views::View* card) {
    auto* store = phone_sync::ShareStore::Get();
    store->EnsureLoaded();
    if (!share_subscription_) {
      share_subscription_ = store->Subscribe(base::BindRepeating([](base::WeakPtr<SettingsView> view, phone_sync::ShareStore::Change change) {
        // (a choice the person just made is already on screen: the page is drawn again when the choice was read, and when a save did not work or worked again)
        if (view && change != phone_sync::ShareStore::Change::kChosen && view->section_ == kPageAccount) view->QueueSelect(kPageAccount);
      }, weak_.GetWeakPtr()));
    }
    const bool loaded = store->loaded();
    const phone_sync::ShareSettings share = store->settings();
    const std::u16string title = u"Share open tabs with your other computers and phones";
    auto* row = Row(card, title);
    auto* toggle = row->AddChildView(std::make_unique<SettingsSwitch>());
    StyleToggle(toggle);
    toggle->GetViewAccessibility().SetName(title);
    toggle->SetIsOn(share.open_tabs);
    toggle->SetEnabled(loaded);
    toggle->SetCallback(base::BindRepeating([](views::ToggleButton* toggle) { phone_sync::ShareStore::Get()->SetOpenTabs(toggle->GetIsOn()); }, base::Unretained(toggle)));
    Note(card, u"They list this computer’s open tabs under its name, so you can open one there. Private windows, Little Crescent and pages that are not on the web are never shared. Turning this off takes this computer’s tabs off their lists.");
    if (store->write_failed()) Note(card, u"This choice could not be saved on this computer. It holds until Crescent quits, and then it goes back to what was saved before.");
    auto* name_row = Row(card, u"This computer’s name");
    auto* field = name_row->AddChildView(std::make_unique<views::Textfield>());
    field->SetDefaultWidthInChars(18);
    field->SetPlaceholderText(base::UTF8ToUTF16(phone_sync::ShownComputerName("", share.system_name)));  // the name the others show while none is typed
    field->SetText(base::UTF8ToUTF16(share.name));
    field->SetEnabled(loaded);
    field->GetViewAccessibility().SetName(u"This computer’s name");
    computer_name_.SetView(field);
    auto* save = name_row->AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&SettingsView::SaveComputerName, weak_.GetWeakPtr()), u"Save"));
    StyleButton(save);
    save->SetEnabled(loaded);
    save->GetViewAccessibility().SetName(u"Save this computer’s name");
  }
  void SaveComputerName() {
    auto* field = static_cast<views::Textfield*>(computer_name_.view());
    if (!field) return;
    phone_sync::ShareStore::Get()->SetName(base::UTF16ToUTF8(field->GetText()));
  }
  // Draws the page on show again where it is (a control of it changed something it shows). After the dispatch that asked returns, so a button is not deleted from its own callback;
  // and only if that page is still the one on show.
  void QueueSelect(size_t section) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&SettingsView::Refresh, weak_.GetWeakPtr(), section));
  }
  void Refresh(size_t section) {
    if (section != section_) return;
    // The Keybindings file tab is never built again under the person: it is changed where it is.
    if (keys_pane_) {
      UpdateKeybindingsFile();
      return;
    }
#if BUILDFLAG(IS_MAC)
    // While a move's card stands alone, its progress changes nothing but the card.
    if (section == kPageAccount && UpdateHostedMoveInPlace()) return;
#endif
    Select(section, sub_, /*record=*/false);
  }
  // Goes to a page (or the page below it): a sidebar item, or a row that opens one.
  void QueueGo(size_t section) { QueueGoSub(section, 0); }
  void QueueGoSub(size_t section, size_t sub) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&SettingsView::GoTo, weak_.GetWeakPtr(), section, sub));
  }
  void GoTo(size_t section, size_t sub) { Select(section, sub, /*record=*/true); }
  base::RepeatingClosure Command(int command) {
    return base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser, int command) {
      if (browser && chrome::IsCommandEnabled(browser.get(), command)) chrome::ExecuteCommand(browser.get(), command);
    }, browser_, command);
  }
  base::WeakPtr<BrowserWindowInterface> browser_;
  raw_ptr<views::DialogDelegate> dialog_;
  raw_ptr<views::View> body_ = nullptr;
  scoped_refptr<ui::SelectFileDialog> folder_dialog_;
  base::WeakPtr<views::Widget> rename_dialog_;
  base::WeakPtr<views::Widget> document_dialog_;
  base::WeakPtr<views::Widget> route_dialog_;
  base::WeakPtr<views::Widget> translation_dialog_;
  base::WeakPtr<views::Widget> essential_dialog_;
  base::WeakPtr<views::Widget> shortcut_dialog_;
  base::WeakPtr<views::Widget> previews_dialog_;
  std::optional<std::string> export_data_;
  bool export_bookmarks_ = false;  // what export_data_ holds
  std::u16string export_status_;
#if !BUILDFLAG(IS_WIN)
  size_t commands_from_ = 0;                // the first of the commands that wait which the page shows
  std::vector<base::CallbackListSubscription> search_words_loaded_;
  std::vector<std::unique_ptr<SearchEnginesWatch>> search_engines_watched_;
  base::CallbackListSubscription command_files_;  // while commands are shown
  std::vector<ShownCommand> commands_shown_;  // the commands that wait, as the page shows them
  size_t commands_from_row_ = 0, command_rows_ = 0;  // their rows in the card
#endif
  std::u16string translation_status_;
  raw_ptr<views::Textfield> shortcut_search_ = nullptr;
  base::CallbackListSubscription shortcut_search_changed_;
  raw_ptr<views::View> shortcut_rows_ = nullptr;
  raw_ptr<views::Label> shortcut_count_ = nullptr;
  raw_ptr<views::View> shortcut_tabs_ = nullptr;
  raw_ptr<KeybindingsFilePane> keys_pane_ = nullptr;  // while the Keybindings file tab is on show
  bool only_key_changes_ = false;
  std::u16string shortcut_query_;
  std::u16string shortcut_status_;
  bool switching_profile_ = false;
  base::CallbackListSubscription cloud_subscription_;
  std::string themed_asks_key_;                          // the questions Appearance shows (ThemedAskKey)
  base::CallbackListSubscription config_subscription_;  // Settings > Advanced > Config folder follows the files
  std::u16string config_folder_status_;                 // "could not be created", until the next press
  std::u16string config_status_text_;                    // what the status line shows now
  views::ViewTracker config_status_label_;               // the status line; gone when the page is rebuilt
  std::u16string config_hooks_text_;                     // and the hooks line under it
  views::ViewTracker config_hooks_label_;
  std::array<views::ViewTracker, config::kExampleFileCount> config_file_rows_;     // one row for each file with a shipped example
  std::array<views::ViewTracker, config::kExampleFileCount> config_file_buttons_;  // and its button
  config::ExampleNote config_note_;                                              // what the last Copy example or Reset said
  bool config_request_pending_ = false;                                          // one of them is on its way
  views::ViewTracker config_note_label_;
  base::WeakPtr<views::Widget> config_dialog_;                                    // the reset confirmation, then what it changed
  base::CallbackListSubscription link_file_subscription_;  // the Links page follows links.toml and the list of Profiles
  base::CallbackListSubscription rules_file_subscription_;  // …and rules.toml
  base::CallbackListSubscription file_keys_subscription_;  // the Shortcuts page follows keybindings.toml
  base::CallbackListSubscription shortcut_file_subscription_;
  base::CallbackListSubscription keys_text_subscription_;  // while the Keybindings file tab is on show
  std::pair<std::string, config::KeybindingsResolved> shortcut_state_;
  config::MenusResolved shortcut_menus_;  // menus.toml as the Shortcuts page was drawn: the names it gives commands
  base::CallbackListSubscription file_settings_subscription_;  // the page follows settings.toml's state (a link, a mistake) as well as its values
  std::map<std::string, std::u16string> file_write_failures_;  // a setting's last failed change of settings.toml, shown under its control
  // Settings > Account, signed out: the provider whose sign-in is under way ("" when none), and what it says (a sign-in that ended says how, until the next press).
  std::string social_provider_;
  bool social_cancelling_ = false;
  std::u16string social_status_;
  base::CallbackListSubscription phone_sync_subscription_;
#if BUILDFLAG(IS_MAC)
  std::u16string hosted_profile_status_;
  std::string hosted_kit_;  // the Recovery Kit while its code is shown (HostedKitRows), in memory only
  std::string hosted_kit_of_;  // whose it is (HostedKitOwner)
  std::u16string hosted_kit_note_;  // how reading, copying or saving it went
#endif
  base::DictValue vpn_state_;  // the last answer of crescent/hub_routes.h, of the SAVED route, shown by VpnCard
  bool vpn_requested_ = false;
  bool vpn_requested_as_host_ = false;  // the role the last request was made in (VpnCard asks again when it changed)
  bool vpn_busy_ = false;
  // Whether this window already checked the joined Mac's VPN route by itself (OnVpnState).
  bool vpn_auto_checked_ = false;
  // Settings > Account > Away from home: whether the card is open (kept across page rebuilds), the tile chosen ("" = the saved route's), the last
  // check of a provider on the Hub Mac and which provider it was (the saved route is vpn_state_), and which card PhoneSyncCard asked VpnCard to build.
  bool vpn_expanded_ = false;
  std::string vpn_selected_;
  base::DictValue vpn_check_state_;
  std::string vpn_check_provider_;
  enum class VpnCardMode { kNone, kHost, kJoined };
  VpnCardMode vpn_card_mode_ = VpnCardMode::kNone;
  views::ViewTracker vpn_address_;
  views::ViewTracker computer_name_;  // the field of "This computer’s name" while the phone sync card shows it
  base::CallbackListSubscription theme_sync_subscription_;
  base::CallbackListSubscription share_subscription_;  // the choice of sharing open tabs was read, or a save of it ended
#if BUILDFLAG(IS_MAC)
  base::CallbackListSubscription join_subscription_;
  base::CallbackListSubscription mac_sync_subscription_;
  base::CallbackListSubscription hub_move_subscription_;
  base::CallbackListSubscription follow_subscription_;
  base::CallbackListSubscription superboost_subscription_;  // the boosts changed (crescent/superboost_engine.h)
  bool hub_move_checking_ = false;  // the Hub has been asked whether it can be moved (before the confirmation)
#if BUILDFLAG(IS_MAC)
  base::CallbackListSubscription hosted_move_subscription_;
  raw_ptr<HostedMoveCard> hosted_move_card_ = nullptr;  // while the account page shows one
  std::u16string hosted_move_page_;      // what stood around it when the page was drawn (HostedMovePage)
  std::string hosted_move_said_;         // what of it a screen reader was last told
  std::u16string hosted_move_kit_note_;  // how copying or saving the new Recovery Kit went
  std::u16string hosted_move_refused_;   // why the last start did not start
  bool hosted_move_starting_ = false;
  bool hosted_move_wants_focus_ = false;
  crescent::hosted_move::CloudPlan cloud_plan_ = crescent::hosted_move::CloudPlan::kUnknown;
  std::optional<std::u16string> cloud_plan_for_;  // whose access was asked
  base::CallbackListSubscription plan_end_subscription_;
  std::string plan_end_page_;                           // what the plan's card said when the page was drawn (PlanEndPage)
  bool plan_end_list_ = false;                          // the list of computers stands in the card's place
  std::string plan_end_chosen_, plan_end_chosen_name_;  // the computer just chosen from it
#endif
  views::ViewTracker join_code_;
  views::ViewTracker join_route_;
  std::u16string join_route_text_;  // what was typed in the Hub address field, kept across page rebuilds
  base::CallbackListSubscription join_route_changed_;
  bool join_route_open_ = false;  // the Hub address field is shown (Change…), kept across page rebuilds
#endif
  base::CallbackListSubscription default_zoom_changed_;
  base::CallbackListSubscription user_themes_subscription_;
  base::CallbackListSubscription blocking_available_;
  // Settings › Advanced › Snapshots: the second step of Delete All, and the views the listing fills in when it arrives.
  bool confirm_delete_snapshots_ = false;
  int snapshot_listing_ = 0;
  static constexpr size_t kSnapshotsPage = 30;
  size_t snapshots_shown_ = kSnapshotsPage;  // kept while Settings is open, so a Delete doesn't fold the list back
  SnapshotListing snapshots_;
  bool snapshots_loaded_ = false;
  bool snapshots_stale_ = true;
#if !BUILDFLAG(IS_WIN)
  // Settings > Advanced > Secrets: the names, never a value.
  base::CallbackListSubscription secrets_subscription_, secrets_config_subscription_, secrets_pages_subscription_;
  std::optional<SecretsListing> secrets_listing_;  // none until the first answer
  std::vector<config::SecretUse> secret_uses_;     // as the card was drawn
  std::u16string secrets_result_;                  // what came of the last change
  int secrets_ask_ = 0;                            // the listing that is waited for; an earlier one is not used
  base::WeakPtr<views::Widget> secret_dialog_;
  base::CallbackListSubscription scripts_subscription_;  // the Scripts card follows the grants
  std::vector<control::LogGroup> script_log_;
  bool script_log_read_ = false;
  bool script_log_stale_ = true;
  std::u16string script_stopped_;  // what the last "Stop this script" did, until Refresh
  // Settings > Advanced > Changes.
  static constexpr size_t kConfigChangesStep = 20;
  base::CallbackListSubscription changes_subscription_;  // listed again when something was recorded
  views::ViewTracker changes_list_;                      // the rows; gone when another page is on show
  ConfigHistoryRows changes_;
  size_t changes_shown_ = kConfigChangesStep;  // how many are asked for
  int changes_ask_ = 0;                        // the listing that is waited for; an earlier one is not used
  bool changes_stale_ = true;
  base::WeakPtr<views::Widget> changes_dialog_;  // of config_dialog_ the one that the Changes card opened
  int changes_forgets_ = 0;                      // ConfigService::history_forgets() when the page last looked
  bool changes_read_ = false;
  std::string changes_result_;   // what came of the last undo or Forget
  std::string changes_damaged_;  // the name of a damaged history, said while this window is open
  config::WaitingVersions code_waiting_;  // Settings > Mods > Code from elsewhere
  views::ViewTracker shared_files_said_;  // Settings > Advanced > Share your setup: what the last press said
  base::CallbackListSubscription code_subscription_;  // listed again when what waits changes
  base::CallbackListSubscription pages_subscription_;  // Settings > Pages is drawn again when the schedule, the pages or the mods change
#if !BUILDFLAG(IS_WIN)
  base::CallbackListSubscription mods_subscription_;  // Settings > Mods is drawn again when the engine's statuses change
  std::string mods_result_;                            // what came of the last turn-on or Show files
#endif
  bool code_waiting_requested_ = false;
  bool code_waiting_read_ = false;
  std::string code_result_;
#endif
  views::ViewTracker snapshot_usage_;
  views::ViewTracker snapshot_list_;
  size_t section_ = 0;
  size_t sub_ = 0;  // 0 the page itself; 1 the page below it (a Profile's own settings)
  std::vector<raw_ptr<SettingsTabButton>> buttons_;
  raw_ptr<views::View> content_ = nullptr;
  raw_ptr<views::ScrollView> scroll_ = nullptr;
  raw_ptr<views::View> arrows_ = nullptr;  // the pill that holds Back and Forward
  raw_ptr<views::ImageButton> back_ = nullptr;
  raw_ptr<views::ImageButton> forward_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
  // The pages seen in this window, for Back and Forward, and where in them the page on show is.
  struct PageRef { size_t section; size_t sub; };
  std::vector<PageRef> history_;
  size_t history_index_ = 0;
  raw_ptr<views::View> last_header_ = nullptr;  // the section header last added to the page, so a group right after it needs no gap
  raw_ptr<ProfileThemeSection> theme_section_ = nullptr;  // the Theme section, while a Profile's page is on show
  PickedColourMemory picked_colours_;  // as long as the window: the Custom dot stays after a shade is chosen
  bool theme_saved_ = false;           // Save as Theme gave the Profile a new theme
  base::ScopedObservation<TemplateURLService, TemplateURLServiceObserver> search_observation_{this};
  bool profiles_refresh_pending_ = false;
  bool general_refresh_wanted_ = false;
  std::u16string unknown_private_engine_;  // settings.toml's private_engine when this Profile has no such engine (shown under the control)
  base::ScopedObservation<ProfileManager, ProfileManagerObserver> manager_observation_{this};
  base::ScopedObservation<ProfileAttributesStorage, ProfileAttributesStorageObserver> attributes_observation_{this};
  base::ScopedMultiSourceObservation<Profile, ProfileObserver> profile_observations_{this};
  SettingsPrefObservations profile_pref_changes_;
  PrefChangeRegistrar local_changes_;
  std::map<base::FilePath, std::optional<size_t>> saved_space_counts_;
  std::set<base::FilePath> pending_space_counts_;
  std::unique_ptr<DefaultBrowserStatus> default_browser_;
  raw_ptr<views::Label> default_title_ = nullptr;
  raw_ptr<views::Label> default_detail_ = nullptr;
  raw_ptr<views::LabelButton> default_button_ = nullptr;
  // The card has shown an answer since it was built; later changes are
  // announced.
  bool default_answer_shown_ = false;
  base::ScopedObservation<views::Widget, views::WidgetObserver> widget_observation_{this};
  base::WeakPtrFactory<SettingsView> weak_{this};
};
BEGIN_METADATA(SettingsView)
END_METADATA
#if BUILDFLAG(IS_MAC)
// The Settings window's native widget: the page runs under a transparent title bar with no title drawn (the title is still set, for accessibility and the Window menu), and the
// sidebar fills the left column behind the traffic lights.
// The bar across the top moves the window, as a title bar does, in both columns; Back and Forward keep their clicks (and AppKit keeps the traffic lights').
class SettingsNativeWidgetMac : public views::NativeWidgetMac {
 public:
  explicit SettingsNativeWidgetMac(views::internal::NativeWidgetDelegate* delegate) : views::NativeWidgetMac(delegate) {}
 protected:
  std::unique_ptr<views::FrameView> CreateFrameView() override {
    auto frame = views::NativeWidgetMac::CreateFrameView();
    frame->set_non_client_hit_test_callback(base::BindRepeating([](views::FrameView* frame, const gfx::Point& point) -> int {
      auto* widget = frame->GetWidget();
      auto* view = widget && widget->widget_delegate() ? views::AsViewClass<SettingsView>(widget->widget_delegate()->GetContentsView()) : nullptr;
      return view && view->InDragArea(views::View::ConvertPointToTarget(frame, view, point)) ? HTCAPTION : HTNOWHERE;
    }, base::Unretained(frame.get())));
    return frame;
  }
  void PopulateCreateWindowParams(const views::Widget::InitParams& widget_params, remote_cocoa::mojom::CreateWindowParams* params) override {
    views::NativeWidgetMac::PopulateCreateWindowParams(widget_params, params);
    constexpr uint64_t kFullSizeContentView = 1ull << 15;  // NSWindowStyleMaskFullSizeContentView
    params->style_mask |= kFullSizeContentView;
    params->titlebar_appears_transparent = true;
    params->window_title_hidden = true;
  }
};
#endif
bool ShowCrescentSettingsAt(BrowserWindowInterface* browser, size_t section, size_t sub, bool navigate) {
  if (!browser || browser->GetProfile()->IsOffTheRecord()) return false;
#if BUILDFLAG(IS_MAC)
  // While a plan that ended covers the browser, nothing opens over the panel; "true", or Chromium's own settings page would open in a tab instead. (The app menu's Settings… is no command.)
  if (crescent::plan_end::Blocked()) return true;
#endif
  auto* owner = BrowserView::GetBrowserViewForBrowser(browser);
  if (!owner) return false;
  if (!owner->GetProperty(kSettingsWindow))
    owner->SetProperty(kSettingsWindow, std::make_unique<CrescentSettingsWindow>());
  auto* state = owner->GetProperty(kSettingsWindow);
  if (state->widget && !state->widget->IsClosed()) {
    // Already open: shown, and taken to the page asked for when the caller named one (another Profile's Settings opens on that Profile's page).
    if (navigate) {
      if (auto* view = views::AsViewClass<SettingsView>(state->widget->widget_delegate()->GetContentsView())) view->ShowPage(section, sub);
    }
    state->widget->Show();
    state->widget->Activate();
    return true;
  }
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetTitle(std::u16string(kSections[section]));
  dialog->SetShowCloseButton(true);
  dialog->set_use_custom_frame(false);
  dialog->set_margins(gfx::Insets());
  dialog->SetButtons(0);
  dialog->SetModalType(ui::mojom::ModalType::kNone);
  dialog->SetCanResize(true);
  dialog->SetContentsView(std::make_unique<SettingsView>(browser, dialog.get(), section, sub));
#if BUILDFLAG(IS_MAC)
  // As CreateDialogWidget makes it, with the native widget above.
  auto* widget = new views::Widget;
  views::Widget::InitParams params = views::DialogDelegate::GetDialogWidgetInitParams(dialog.release(), browser->GetWindow()->GetNativeWindow(), gfx::NativeView(), gfx::Rect());
  params.native_widget = new SettingsNativeWidgetMac(widget);
  widget->Init(std::move(params));
  ConfigureSettingsWindowChrome(widget->GetNativeWindow());
#else
  auto* widget = views::DialogDelegate::CreateDialogWidget(std::move(dialog), browser->GetWindow()->GetNativeWindow(), gfx::NativeView());
  // Settings is dark whatever the system's mode is. Told so, its labels keep their light colours (they are otherwise darkened to read on a light window) and
  // its title bar is dark too.
  widget->SetColorModeOverride(ui::ColorProviderKey::ColorMode::kDark);
#endif
  state->widget = widget->GetWeakPtr();
  widget->Show();
  return true;
}
}  // namespace
bool CanCreateDocument(BrowserWindowInterface* browser) {
  return browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
      !browser->GetProfile()->IsOffTheRecord() && DocumentCreationURL(browser->GetProfile()->GetPrefs()).is_valid();
}
void CreateDocument(BrowserWindowInterface* browser) {
  if (!CanCreateDocument(browser)) return;
  NavigateParams params(browser, DocumentCreationURL(browser->GetProfile()->GetPrefs()), ui::PAGE_TRANSITION_TYPED);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  Navigate(&params);
}
ExportAttempt BuildCrescentExportText(BrowserWindowInterface* browser) {
  ExportAttempt attempt;
  if (!browser) return attempt;
  if (!SettingsSpaceCount(browser->GetProfile()->GetPrefs())) {
    attempt.why = "SPACES_MALFORMED";
    return attempt;
  }
  if (!ArchiveReady(browser)) {
    attempt.archive_loading = true;
    attempt.why = "ARCHIVE_LOADING";
    return attempt;
  }
  attempt.text = base::WriteJsonWithOptions(BuildExportData(browser), base::JSONWriter::OPTIONS_PRETTY_PRINT);
  if (!attempt.text) attempt.why = "NOT_WRITTEN";
  return attempt;
}
bool ShowCrescentSettings(BrowserWindowInterface* browser) { return ShowCrescentSettingsAt(browser, kPageGeneral, 0, /*navigate=*/false); }
bool ShowCrescentAccountSettings(BrowserWindowInterface* browser) { return ShowCrescentSettingsAt(browser, kPageAccount, 0, /*navigate=*/true); }
}  // namespace crescent
