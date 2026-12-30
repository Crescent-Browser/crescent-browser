// Copyright 2026 Crescent Authors. MIT License.
#include <iterator>
#include "build/build_config.h"
#include "crescent/boost_views.h"
#include "crescent/command_bar.h"
#include "crescent/row_glide.h"
#include "crescent/subtle_scroll.h"
#include "base/trace_event/trace_event.h"
#include "crescent/space_theme_editor.h"
#include "crescent/download_count.h"
#include "crescent/download_indicator.h"
#include "crescent/download_choices.h"
#include "crescent/download_choices_chromium.h"
#include "crescent/download_indicator_policy.h"
#include "crescent/now_playing.h"
#include "crescent/page_bar.h"
#include "crescent/page_bar_policy.h"
#include "crescent/download_names.h"
#include "crescent/download_warning_views.h"
#include "crescent/download_filter_policy.h"
#include "crescent/archive_policy.h"
#include "base/strings/string_util.h"
#include "crescent/library_profile_observer.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "net/base/mime_util.h"
#include "crescent/profile_handoff.h"
#include "crescent/workspace_commands.h"
#include "crescent/library_controls.h"
#include "crescent/tab_appearance.h"
#include "crescent/library_profile_observer.h"
#include "crescent/workspace_prefs.h"
#include "crescent/snooze_icon.h"
#include "crescent/space_icon_policy.h"
#include "crescent/space_row.h"
#include "crescent/bulk_tabs.h"
#include "crescent/spaces_page_policy.h"
#include "crescent/card_favorites.h"
#include "crescent/drop_mark.h"
#include "crescent/sidebar_row_metrics.h"
#include "crescent/sidebar_header_policy.h"
#include "crescent/space_title_row_policy.h"
#include "crescent/split_row.h"
#include "crescent/spaces_board_policy.h"
#include "crescent/spaces_snoozed_policy.h"
#include "crescent/spaces_today_policy.h"
#include "crescent/split_close.h"
#include "crescent/profile_delete.h"
#include "ui/views/view_tracker.h"
#include "base/memory/ptr_util.h"
#include "base/no_destructor.h"
#include "base/containers/lru_cache.h"
#include "crescent/row_block.h"
#include "crescent/sidebar_row_drop.h"
#include "base/json/json_writer.h"
#include "crescent/sidebar_refresh_policy.h"
#include "crescent/sidebar_row_list.h"
#include "crescent/page_icon.h"
#include "ui/views/layout/proposed_layout.h"
#include "base/memory/raw_ptr.h"
#include "ui/views/focus/focus_manager.h"
#include "crescent/folder_registry.h"
#include "crescent/sidebar_commands.h"
#include "crescent/prism_views.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/themes.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "ui/compositor/layer.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "ui/gfx/canvas.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/favicon_status.h"
#include "content/public/browser/navigation_controller.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/icon_manager.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/common/pref_names.h"
#include "components/tabs/public/tab_interface.h"
#include "components/prefs/pref_change_registrar.h"
#include "chrome/app/chrome_command_ids.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "base/i18n/time_formatting.h"
#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>
#include "base/auto_reset.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/case_conversion.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "chrome/browser/download/download_commands.h"
#include "chrome/browser/download/download_core_service.h"
#include "chrome/browser/download/download_core_service_factory.h"
#include "chrome/browser/download/download_history.h"
#include "chrome/browser/download/download_item_model.h"
#include "chrome/browser/download/download_item_warning_data.h"
#include "chrome/browser/picture_in_picture/picture_in_picture_occlusion_observer.h"
#include "chrome/browser/picture_in_picture/scoped_picture_in_picture_occlusion_observation.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/tab_strip_region_view.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h"
#include "chrome/browser/ui/views/download/bubble/download_toolbar_ui_controller.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/download/public/common/download_item.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/download_manager.h"
#include "services/data_decoder/public/cpp/decode_image.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "crescent/profile_restoring.h"
#include "crescent/settings_features.h"
#include "crescent/space_menu.h"
#include "crescent/space_card_footer_policy.h"
#include "crescent/space_drag_policy.h"
#include "ui/base/cursor/cursor.h"
#include "ui/base/cursor/mojom/cursor_type.mojom.h"
#include "ui/compositor/layer_animator.h"
#include "ui/compositor/scoped_layer_animation_settings.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/linear_animation.h"
#include "ui/views/vector_icons.h"
#include "ui/views/view_class_properties.h"
#include "crescent/split_row_policy.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/image/image_skia_operations.h"
#include "ui/gfx/image/image_skia_rep.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/scoped_canvas.h"
#include "base/i18n/icubridge/date_time_formatter.h"
#include "base/i18n/icubridge/icu_bridge.h"
#include "base/i18n/rtl.h"
#include "ui/gfx/text_utils.h"
#include "ui/native_theme/native_theme.h"
#include "ui/gfx/vector_icon_types.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/bubble/bubble_frame_view.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/image_button_factory.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/controls/progress_bar.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "skia/ext/image_operations.h"
#include "base/callback_list.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/layout/layout_provider.h"
#include "ui/views/window/dialog_delegate.h"
#include "ui/views/view_utils.h"
// The list inside the sidebar (SidebarDownloadsPanel).
#include "base/scoped_multi_source_observation.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/views/event_monitor.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_targeter.h"
#include "ui/views/view_targeter_delegate.h"
#include "ui/views/view_tracker.h"

namespace crescent {
// The Spaces page built again now (below; what the rest of the browser asks for is RefreshLibrarySpaces).
void RebuildLibrarySpaces(BrowserWindowInterface* browser);
namespace {
using Window = base::WeakPtr<BrowserWindowInterface>;
using Item = download::DownloadItem;
constexpr int kDeleteFile = 100, kRemoveHistory = 101;
// The download button's own menu.
constexpr int kRecentList = 1, kAllDownloads = 2;
// Cocoa menus run a native nested loop without a Views MenuController.
// Keep their anchors alive when download observers fire inside that loop.
int download_menu_depth = 0;
// The Library (Archive) button's glyph: a lidded box, as Arc draws its archive: a wide lid over a rounded box with a
// slot for the hand. An original Crescent glyph (no source-product assets copied), on the 20-unit canvas of the footer's
// "+" and drawn at its size, in strokes.
constexpr gfx::PathElement kLibraryPath[] = {
    gfx::CANVAS_DIMENSIONS, 20,
    gfx::STROKE, 1.6f,
    // The lid, a little wider than the box,
    gfx::ROUND_RECT, 2.5f, 3.5f, 15, 3.5f, 1.2f,
    // the box under it, open-topped to the lid, with rounded corners at its foot,
    gfx::MOVE_TO, 4.5f, 7, gfx::V_LINE_TO, 15,
    gfx::R_ARC_TO, 2, 2, 0, false, false, 2, 2,
    gfx::H_LINE_TO, 13.5f,
    gfx::R_ARC_TO, 2, 2, 0, false, false, 2, -2,
    gfx::V_LINE_TO, 7,
    // and the slot of its handle.
    gfx::MOVE_TO, 8, 10.75f, gfx::H_LINE_TO, 12};
constexpr gfx::VectorIconRep kLibraryReps[] = {{kLibraryPath}};
constexpr gfx::VectorIcon kLibraryIcon(kLibraryReps, 1, "CrescentLibrary");
// The download arrow inside the ring (DownloadRing): an arrow onto a line. An original Crescent glyph, on the same canvas.
constexpr gfx::PathElement kDownloadArrowPath[] = {
    gfx::CANVAS_DIMENSIONS, 20,
    gfx::STROKE, 1.7f,
    gfx::MOVE_TO, 10, 5, gfx::V_LINE_TO, 11.6f,
    gfx::MOVE_TO, 7.1f, 9, gfx::LINE_TO, 10, 11.9f, gfx::LINE_TO, 12.9f, 9,
    gfx::MOVE_TO, 7, 14.7f, gfx::H_LINE_TO, 13};
constexpr gfx::VectorIconRep kDownloadArrowReps[] = {{kDownloadArrowPath}};
constexpr gfx::VectorIcon kDownloadArrowIcon(kDownloadArrowReps, 1, "CrescentDownloadArrow");
// The move cross on a Space card's footer (Arc's drag handle): an arrow up, down, left and right from the centre.
constexpr gfx::PathElement kMoveCrossPath[] = {
    gfx::CANVAS_DIMENSIONS, 20,
    // (a stroke as heavy as the "⋯" beside it is dark: thinner, it read as a disabled control on a dark card)
    gfx::STROKE, 2.2f,
    // The two lines through the centre,
    gfx::MOVE_TO, 10, 3, gfx::LINE_TO, 10, 17,
    gfx::MOVE_TO, 3, 10, gfx::LINE_TO, 17, 10,
    // and the head of each arrow at its end.
    gfx::MOVE_TO, 7.5f, 5.5f, gfx::LINE_TO, 10, 3, gfx::LINE_TO, 12.5f, 5.5f,
    gfx::MOVE_TO, 7.5f, 14.5f, gfx::LINE_TO, 10, 17, gfx::LINE_TO, 12.5f, 14.5f,
    gfx::MOVE_TO, 5.5f, 7.5f, gfx::LINE_TO, 3, 10, gfx::LINE_TO, 5.5f, 12.5f,
    gfx::MOVE_TO, 14.5f, 7.5f, gfx::LINE_TO, 17, 10, gfx::LINE_TO, 14.5f, 12.5f};
constexpr gfx::VectorIconRep kMoveCrossReps[] = {{kMoveCrossPath}};
constexpr gfx::VectorIcon kMoveCrossIcon(kMoveCrossReps, 1, "CrescentMoveCross");
// The Library's Archived Tabs page: an archive box. Original Crescent glyph; no
// source-product assets copied.
constexpr gfx::PathElement kArchiveBoxPath[] = {
    gfx::CANVAS_DIMENSIONS, 24, gfx::STROKE, 1.8f,
    gfx::ROUND_RECT, 3, 4, 18, 4, 1,
    gfx::MOVE_TO, 5, 8, gfx::V_LINE_TO, 20, gfx::H_LINE_TO, 19,
    gfx::V_LINE_TO, 8, gfx::MOVE_TO, 10, 12, gfx::H_LINE_TO, 14};
constexpr gfx::VectorIconRep kArchiveBoxReps[] = {{kArchiveBoxPath}};
constexpr gfx::VectorIcon kArchiveBoxIcon(kArchiveBoxReps, 1, "CrescentArchiveBox");
// Where a download lives: `profile`, whose manager holds it, and `window`, the window whose list shows it (its dialogs and pages open there). The
// Downloads page lists every loaded Profile's downloads, so the two can be of different Profiles.
struct DownloadOwner {
  Window window;
  base::WeakPtr<Profile> profile;
};
// The download with `guid` in its owner's Profile (a private window's downloads are its own).
Item* FindDownload(const DownloadOwner& owner, const std::string& guid) {
  return owner.window && owner.profile ? FindListedDownload(owner.profile.get(), guid) : nullptr;
}
// The window that answers a held download's choices (Chromium's popup of that window does): the list's own window for its own Profile's
// downloads, else the Profile's most recently used window; none when that Profile has no window (the download's choices cannot be pressed).
Window ChoiceWindow(const DownloadOwner& owner) {
  if (!owner.window || !owner.profile) return Window();
  if (owner.window->GetProfile() == owner.profile.get()) return owner.window;
  Window found;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetProfile() == owner.profile.get() && window->GetType() == BrowserWindowInterface::TYPE_NORMAL) found = window->GetWeakPtr();
    return !found;
  });
  return found;
}
bool HasSafeFile(Item* item) {
  return item && item->GetState() == Item::COMPLETE && !item->IsDangerous() &&
      !item->IsInsecure() && !item->GetFileExternallyRemoved() &&
      !item->GetFullPath().empty();
}
// A download as Chromium's popup reads it, and what its row may do
// (crescent/download_choices.h).
struct ListedDownload {
  DownloadReading reading;
  DownloadRowPlan plan;
};
ListedDownload ReadListed(Item* item) {
  ListedDownload listed{.reading = ReadDownload(item)};
  listed.plan = PlanDownloadRow(listed.reading.facts);
  return listed;
}
// The file a download's type is read from.
base::FilePath TypedPath(Item* item) {
  base::FilePath path = item->GetTargetFilePath();
  return path.empty() ? item->GetFileNameToReportUser() : path;
}
// What a download is, from its file's extension, not the type the server
// declared (which can call a program an image): it picks the Media tiles and
// the type filters.
std::string FileType(Item* item) {
  std::string type;
  return net::GetWellKnownMimeTypeFromFile(TypedPath(item), &type) ? type : std::string();
}
// Its file's extension, lower case, without the dot (the types with no well-known one, as the archives').
std::string FileExtension(Item* item) {
  std::string extension = base::ToLowerASCII(base::FilePath(TypedPath(item).FinalExtension()).AsUTF8Unsafe());
  if (!extension.empty()) extension.erase(0, 1);
  return extension;
}
void ConfirmDelete(DownloadOwner owner, std::string guid) {
  auto* item = FindDownload(owner, guid);
  if (!HasSafeFile(item)) return;
  const auto path = item->GetFullPath();
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetTitle(u"Delete downloaded file?");
  dialog->set_margins(views::LayoutProvider::Get()->GetDialogInsetsForContentType(views::DialogContentType::kText, views::DialogContentType::kText));
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Delete File");
  auto text = std::make_unique<views::Label>(u"Permanently delete “" +
      ElideDownloadName(DownloadDisplayName(path.BaseName().LossyDisplayName())) + u"” from this computer?");
  text->SetAllowCharacterBreak(true);
  text->SetMultiLine(true);
  text->SetMaximumWidth(380);
  text->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  text->SetSubpixelRenderingEnabled(false);
  dialog->SetContentsView(std::move(text));
  dialog->SetAcceptCallback(base::BindOnce([](DownloadOwner owner, std::string guid, base::FilePath path) {
    auto* current = FindDownload(owner, guid);
    if (!HasSafeFile(current) || current->GetFullPath() != path) return;
    current->DeleteFile(base::BindOnce([](Window window, bool success) {
      if (success || !window) return;
      auto error = std::make_unique<views::DialogDelegate>();
      error->SetTitle(u"File could not be deleted");
      error->set_margins(views::LayoutProvider::Get()->GetDialogInsetsForContentType(views::DialogContentType::kText, views::DialogContentType::kText));
      error->SetModalType(ui::mojom::ModalType::kWindow);
      error->SetButtons(static_cast<int>(ui::mojom::DialogButton::kOk));
      error->SetContentsView(std::make_unique<views::Label>(u"The file may have moved or its permissions changed."));
      constrained_window::CreateBrowserModalDialogViews(std::move(error),
          window->GetWindow()->GetNativeWindow())->Show();
    }, owner.window));
  }, owner, guid, path));
  constrained_window::CreateBrowserModalDialogViews(std::move(dialog),
      owner.window->GetWindow()->GetNativeWindow())->Show();
}
// A row's click and its menu's commands, except the warning's choices
// (crescent/download_warning_views.h).
void DownloadAction(DownloadOwner owner, std::string guid, int command) {
  auto* item = FindDownload(owner, guid);
  if (!item) return;
  if (command == kDeleteFile) { ConfirmDelete(owner, guid); return; }
  if (command == kRemoveHistory) {
    if (item->GetState() != Item::IN_PROGRESS) item->Remove();
    return;
  }
  const auto native = static_cast<DownloadCommands::Command>(command);
  // Judged as it runs: a file that became held since the row was drawn is not
  // opened, shown or set to open.
  if ((native == DownloadCommands::OPEN_WHEN_COMPLETE || native == DownloadCommands::SHOW_IN_FOLDER) &&
      !MayOpenFromList(ReadListed(item).plan)) return;
  DownloadItemModel model(item);
  DownloadCommands commands(model.GetWeakPtr());
  if (commands.IsCommandEnabled(native)) commands.ExecuteCommand(native);
}
std::u16string Age(base::Time time) {
  return DownloadAgeText(time.is_null() ? std::nullopt : std::make_optional(base::Time::Now() - time));
}
std::u16string DisplayName(Item* item) {
  return DownloadRowName(item);
}
// The site a download came from, for the hover list: the page it was started on, else the address of the file itself.
std::u16string DownloadSite(Item* item) {
  for (const GURL& url : {item->GetTabUrl(), item->GetOriginalUrl()})
    if (url.SchemeIsHTTPOrHTTPS()) return PageBarHost(url);
  return std::u16string();
}
bool StartedToday(Item* item) { return item->GetStartTime() >= base::Time::Now().LocalMidnight(); }
// The hover list's second line of a finished download: "10 min ago · example.com", "Dec 4 · example.com".
std::u16string DownloadWhereFromText(Item* item) {
  const base::Time start = item->GetStartTime();
  if (start.is_null()) return DownloadWhereFrom(std::nullopt, false, {}, DownloadSite(item));
  base::Time::Exploded then, now;
  start.LocalExplode(&then);
  base::Time::Now().LocalExplode(&now);
  const std::u16string date =
      then.year == now.year
          ? base::i18n::IcuBridge::GetInstance().date_time_formatter().Format(start, base::i18n::datetime_options::MD::Medium())
          : base::TimeFormatShortDate(start);
  return DownloadWhereFrom(base::Time::Now() - start, StartedToday(item), date, DownloadSite(item));
}
// What a row says under a download's name: for a held one what Chromium's popup
// says, when a finished one started, else Chromium's progress or failure text.
std::u16string DownloadStatus(Item* item, const ListedDownload& listed) {
  if (listed.plan.held) {
    return listed.plan.click == DownloadRowClick::kShowDownloadsPage ? HeldElsewhereStatus(listed.reading.status)
                                                                    : listed.reading.status;
  }
  if (HasSafeFile(item)) return Age(item->GetStartTime());
  return DownloadItemModel(item).GetStatusText();
}
// A downloaded image's picture, for a row: at most 8 MB read off the UI thread
// and decoded in the sandboxed utility process.
void DecodeDownloadImage(base::FilePath path, gfx::Size size, base::OnceCallback<void(const SkBitmap&)> done) {
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT},
      base::BindOnce([](base::FilePath path) {
        std::string bytes;
        if (!base::ReadFileToStringWithMaxSize(path, &bytes, 8 * 1024 * 1024)) bytes.clear();
        return bytes;
      }, std::move(path)),
      base::BindOnce([](gfx::Size size, base::OnceCallback<void(const SkBitmap&)> done, std::string bytes) {
        if (bytes.empty()) return;
        data_decoder::DecodeImageIsolated(base::as_byte_span(bytes), data_decoder::mojom::ImageCodec::kDefault,
            true, 1024 * 1024, size, std::move(done));
      }, size, std::move(done)));
}
// A row's menu: open, reveal, pause, cancel and delete, as the download allows
// at the moment. A held file is only thrown away here.
class DownloadRowMenu : public views::ContextMenuController, public ui::SimpleMenuModel::Delegate {
 public:
  DownloadRowMenu(DownloadOwner owner, std::string guid) : owner_(std::move(owner)), guid_(std::move(guid)), menu_(this) {}
  bool IsCommandIdEnabled(int command) const override {
    auto* item = FindDownload(owner_, guid_);
    if (!item) return false;
    if (command == kDeleteFile) return HasSafeFile(item);
    if (command == kRemoveHistory) return item->GetState() != Item::IN_PROGRESS;
    const auto native = static_cast<DownloadCommands::Command>(command);
    const ListedDownload listed = ReadListed(item);
    if (native == DownloadCommands::DISCARD) return PlanOffers(listed.plan, native);
    if ((native == DownloadCommands::OPEN_WHEN_COMPLETE || native == DownloadCommands::SHOW_IN_FOLDER) &&
        !MayOpenFromList(listed.plan)) return false;
    DownloadItemModel model(item);
    DownloadCommands commands(model.GetWeakPtr());
    return commands.IsCommandEnabled(native);
  }
  void ExecuteCommand(int command, int) override {
    // Neither a download pointer nor the menu anchor survives this dispatch.
    auto* item = FindDownload(owner_, guid_);
    if (command == DownloadCommands::DISCARD && item) {
      const auto listed = ReadListed(item);
      const bool row = listed.plan.row_button && listed.plan.row_button->command == DownloadCommands::DISCARD;
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
          base::BindOnce(&RunDownloadChoice, ChoiceWindow(owner_), guid_, listed.reading.facts, DownloadCommands::DISCARD, !row));
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&DownloadAction, owner_, guid_, command));
  }
  void ShowContextMenuForViewImpl(views::View* source_view, const gfx::Point& point,
                                  ui::mojom::MenuSourceType source) override {
    menu_.Clear();
    auto* item = FindDownload(owner_, guid_);
    if (!item) return;
    const ListedDownload listed = ReadListed(item);
    const DownloadMenu shown = PlanDownloadMenu(listed.reading.facts, listed.plan);
    if (shown.open) menu_.AddItem(DownloadCommands::OPEN_WHEN_COMPLETE, u"Open");
    if (shown.reveal) {
#if BUILDFLAG(IS_MAC)
      menu_.AddItem(DownloadCommands::SHOW_IN_FOLDER, u"Reveal in Finder");
#else
      menu_.AddItem(DownloadCommands::SHOW_IN_FOLDER, u"Show in Folder");
#endif
    }
    if (shown.pause_or_resume) {
      menu_.AddItem(item->IsPaused() ? DownloadCommands::RESUME : DownloadCommands::PAUSE,
                    item->IsPaused() ? u"Resume" : u"Pause");
    }
    if (shown.cancel) menu_.AddItem(DownloadCommands::CANCEL, u"Cancel Download");
    if (shown.discard) {
      // In Chromium's words ("Delete from history").
      std::u16string label;
      if (listed.plan.row_button && listed.plan.row_button->command == DownloadCommands::DISCARD)
        label = listed.plan.row_button->label;
      for (const DownloadChoice& choice : listed.plan.warning)
        if (choice.command == DownloadCommands::DISCARD) label = choice.label;
      menu_.AddItem(DownloadCommands::DISCARD, label);
    }
    if (menu_.GetItemCount()) menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItem(kDeleteFile, u"Delete File…");
    menu_.AddItem(kRemoveHistory, u"Remove from Download History");
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::CONTEXT_MENU);
    base::AutoReset<int> menu_scope(&download_menu_depth, download_menu_depth + 1);
    runner_->RunMenuAt(source_view->GetWidget(), nullptr, gfx::Rect(point, gfx::Size()),
                       views::MenuAnchorPosition::kTopLeft, source);
  }

 private:
  DownloadOwner owner_;
  const std::string guid_;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
};

// A row's focus ring inside its bounds: the default one, outside them, is cut
// off by the entry around the row.
void KeepFocusRingInside(views::Button* row) {
  views::FocusRing::Install(row);
  views::InstallRoundRectHighlightPathGenerator(row, gfx::Insets(2), 10);
  views::FocusRing::Get(row)->SetOutsetFocusRingDisabled(true);
}
constexpr int kRecentWidth = 316;     // A hover list row with its Cancel button.
constexpr int kListHeight = 440;             // The hover list's rows in a bubble,
constexpr int kListHeightWithWarning = 600;  // and with a warning open in it.
constexpr int kListHeightInSidebar = 4000;   // The sidebar's own share of its height ends it (SidebarListBounds).
constexpr int kRecentThumbnail = 40;  // Its picture or file icon.
// The text beside it in a bubble, never wider than a row with a Cancel button has
// room for: a long name or status can't widen the list. The sidebar's list is as
// wide as the sidebar, and so is its text.
constexpr int kRecentTextWidth = kRecentWidth - kRecentThumbnail - 32 - 8 - 10 - 6;
// The quieter ink of the hover list: its groups' names and the rows' second lines.
SkColor QuietInk(const views::View* view) {
  const SkColor ink = view->GetColorProvider()->GetColor(kColorToolbarButtonIcon);
  const auto* native = ui::NativeTheme::GetInstanceForNativeUi();
  return native && native->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore ? ink : SkColorSetA(ink, 0xB0);
}
// A hover list row, as in Dia: the picture of an image (else the file's type
// icon, or Chromium's warning icon), its name in bold, and when it started and
// the site it came from, how far it has come, or why it is held. The entry
// around it draws the surface under the pointer, which its buttons share.
class RecentDownloadRow : public views::Button {
  METADATA_HEADER(RecentDownloadRow, views::Button)
 public:
  RecentDownloadRow(const DownloadOwner& owner, Item* item, const ListedDownload& listed, bool expanded, bool in_sidebar,
                    PressedCallback pressed)
      : views::Button(std::move(pressed)), menu_(owner, item->GetGuid()), name_(DisplayName(item)),
        held_(listed.plan.held),
        warns_(listed.plan.click == DownloadRowClick::kShowWarning) {
    set_context_menu_controller(&menu_);
    // Reached with the keyboard even without macOS keyboard navigation: its
    // warning is answered from here.
    SetFocusBehavior(FocusBehavior::ALWAYS);
    KeepFocusRingInside(this);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(6, 8, 6, 6), 10));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    // A fixed square with the picture or icon in its middle. The image view
    // takes its image's size, so it places each new image.
    frame_ = AddChildView(std::make_unique<views::View>());
    frame_->SetPreferredSize(gfx::Size(kRecentThumbnail, kRecentThumbnail));
    auto* centred = frame_->SetLayoutManager(std::make_unique<views::BoxLayout>());
    centred->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
    centred->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    picture_ = frame_->AddChildView(std::make_unique<views::ImageView>());
    auto* text = AddChildView(std::make_unique<views::View>());
    text->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                              gfx::Insets(), 2));
    layout->SetFlexForView(text, 1);
    // A long name is shortened in the middle: its end, the real extension,
    // stays in view.
    auto* title = text->AddChildView(std::make_unique<views::Label>(
        name_.empty() ? std::u16string(u"Preparing download…") : name_));
    title->SetElideBehavior(gfx::ELIDE_MIDDLE);
    title->SetEnabledColor(kColorToolbarButtonIcon);
    title->SetFontList(title->font_list().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
    detail_ = text->AddChildView(std::make_unique<views::Label>(
        std::u16string(), views::style::CONTEXT_LABEL, views::style::STYLE_SECONDARY));
    if (!in_sidebar) title->SetMaximumWidthSingleLine(kRecentTextWidth);
    // Why a download is held takes more than a line.
    if (held_) {
      detail_->SetMultiLine(true);
      if (!in_sidebar) detail_->SetMaximumWidth(kRecentTextWidth);
      detail_->SetEnabledColor(listed.reading.text_color);
    } else if (!in_sidebar) {
      detail_->SetMaximumWidthSingleLine(kRecentTextWidth);
    }
    for (views::Label* label : {title, detail_.get()}) {
      label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      label->SetSubpixelRenderingEnabled(false);
    }
    progress_ = text->AddChildView(std::make_unique<views::ProgressBar>());
    progress_->SetPreferredHeight(3);
    // The row takes every click and shows one tooltip.
    frame_->SetCanProcessEventsWithinSubtree(false);
    text->SetCanProcessEventsWithinSubtree(false);
    if (warns_) {
      if (expanded) GetViewAccessibility().SetIsExpanded(); else GetViewAccessibility().SetIsCollapsed();
    }
    Describe(item, listed);
    DrawIcon(listed);
  }
  void UpdateProgress(Item* item, const ListedDownload& listed) { Describe(item, listed); }
  // The list can be long: a file's picture or icon is looked for once its row is in view.
  void LoadPictureOnce(Item* item) {
    if (std::exchange(picture_asked_, true) || held_) return;
    LoadPicture(item);
  }
  void OnThemeChanged() override {
    views::Button::OnThemeChanged();
    if (!held_) detail_->SetEnabledColor(QuietInk(this));
  }

 private:
  void Describe(Item* item, const ListedDownload& listed) {
    const std::u16string status = !listed.plan.held && HasSafeFile(item) ? DownloadWhereFromText(item) : DownloadStatus(item, listed);
    detail_->SetText(status);
    // Held downloads wait for a choice: their bar would only mislead.
    const bool running = item->GetState() == Item::IN_PROGRESS && !held_;
    progress_->SetVisible(running);
    if (running) {
      const int percent = item->PercentComplete();
      progress_->SetPaused(item->IsPaused());
      progress_->SetValue(percent < 0 ? -1.0 : percent / 100.0);
    }
    const std::u16string name = name_.empty() ? std::u16string(u"Preparing download…") : name_;
    GetViewAccessibility().SetName(warns_ ? listed.reading.warning_row_name : name);
    GetViewAccessibility().SetDescription(status);
    SetTooltipText(name + u"\n" + status);
  }
  void DrawIcon(const ListedDownload& listed) {
    frame_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(SK_ColorGRAY, 24), 6));
    if (held_) {
      picture_->SetImage(ui::ImageModel::FromVectorIcon(
          listed.reading.icon ? *listed.reading.icon : vector_icons::kWarningIcon,
          listed.reading.icon ? listed.reading.icon_color : ui::ColorId(ui::kColorAlertMediumSeverityIcon), 24));
      return;
    }
    // Until the row is in view, and where the system has no icon.
    picture_->SetImage(ui::ImageModel::FromVectorIcon(vector_icons::kDraftIcon, kColorToolbarButtonIcon, 24));
  }
  void LoadPicture(Item* item) {
    base::FilePath path = item->GetTargetFilePath();
    if (path.empty()) path = item->GetFileNameToReportUser();
    if (HasSafeFile(item) && FileType(item).starts_with("image/")) {
      DecodeDownloadImage(item->GetFullPath(), gfx::Size(2 * kRecentThumbnail, 2 * kRecentThumbnail),
                          base::BindOnce(&RecentDownloadRow::ShowPicture, weak_.GetWeakPtr()));
    }
    // The system's icon for this kind of file (the file system's type for it,
    // else its name's), looked up off this thread: shown until a picture
    // arrives, and for everything else.
    IconManager* icons = g_browser_process->icon_manager();
    if (gfx::Image* icon = icons->LookupIconFromFilepath(path, IconLoader::NORMAL, 1.0f)) {
      ShowTypeIcon(*icon);
    } else {
      icons->LoadIcon(path, IconLoader::NORMAL, 1.0f,
                      base::BindOnce(&RecentDownloadRow::ShowTypeIcon, weak_.GetWeakPtr()), &icon_tasks_);
    }
  }
  void ShowTypeIcon(gfx::Image icon) {
    if (!has_picture_ && !icon.IsEmpty()) picture_->SetImage(ui::ImageModel::FromImage(icon));
  }
  void ShowPicture(const SkBitmap& bitmap) {
    if (bitmap.drawsNothing()) return;
    // The middle square, for ordinary and Retina screens.
    const int side = std::min(bitmap.width(), bitmap.height());
    SkBitmap square;
    if (!bitmap.extractSubset(&square, SkIRect::MakeXYWH((bitmap.width() - side) / 2,
                                                         (bitmap.height() - side) / 2, side, side))) return;
    gfx::ImageSkia picture;
    for (const int scale : {1, 2}) {
      const SkBitmap small = skia::ImageOperations::Resize(square, skia::ImageOperations::RESIZE_BEST,
                                                           scale * kRecentThumbnail, scale * kRecentThumbnail);
      if (small.drawsNothing()) return;
      picture.AddRepresentation(gfx::ImageSkiaRep(small, scale));
    }
    has_picture_ = true;
    frame_->SetBackground(nullptr);
    picture_->SetCornerRadius(6);
    picture_->SetImage(ui::ImageModel::FromImageSkia(picture));
  }
  DownloadRowMenu menu_;
  const std::u16string name_;
  const bool held_;
  const bool warns_;  // A click opens its warning.
  bool picture_asked_ = false;
  bool has_picture_ = false;
  raw_ptr<views::View> frame_ = nullptr;
  raw_ptr<views::ImageView> picture_ = nullptr;
  raw_ptr<views::Label> detail_ = nullptr;
  raw_ptr<views::ProgressBar> progress_ = nullptr;
  base::CancelableTaskTracker icon_tasks_;
  base::WeakPtrFactory<RecentDownloadRow> weak_{this};
};
BEGIN_METADATA(RecentDownloadRow)
END_METADATA

// A row of the Library's Downloads list, or a tile of its Media page.
class DownloadRow : public LibraryTextButton {
  METADATA_HEADER(DownloadRow, LibraryTextButton)
 public:
  DownloadRow(const DownloadOwner& owner, Item* item, const ListedDownload& listed, bool tile, bool expanded,
              PressedCallback pressed)
      : LibraryTextButton(std::move(pressed), DisplayName(item)),
        tile_(tile), menu_(owner, item->GetGuid()) {
    set_context_menu_controller(&menu_);
    SetFocusBehavior(FocusBehavior::ALWAYS);
    KeepFocusRingInside(this);
    SetTextSubpixelRenderingEnabled(false);
    SetHorizontalAlignment(gfx::ALIGN_LEFT);
    SetMinSize(gfx::Size(0, 58));
    label()->SetMultiLine(true);
    // A name with nowhere to wrap breaks between characters rather than being
    // cut, and a long one is shortened in the middle: either way its end, the
    // real extension, stays in view.
    label()->SetAllowCharacterBreak(true);
    auto name = DisplayName(item);
    name_=name;
    if (name.empty()) name = u"Preparing download…";
    const auto status = DownloadStatus(item, listed);
    std::u16string detail = status;
    if (!tile && !listed.plan.held && HasSafeFile(item)) {
      const auto host = item->GetOriginalUrl().host();
      detail = host.empty() ? status : u"Download from " + base::UTF8ToUTF16(host);
    }
    SetText(tile ? u"" : ElideDownloadName(name) + u"\n" + detail);
    label()->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
    if (tile) {SetPreferredSize(gfx::Size(144,150));SetSelected(true);SetHorizontalAlignment(gfx::ALIGN_CENTER);}
    const bool warns = listed.plan.click == DownloadRowClick::kShowWarning;
    GetViewAccessibility().SetName(warns ? listed.reading.warning_row_name : name);
    if (warns) {
      if (expanded) GetViewAccessibility().SetIsExpanded(); else GetViewAccessibility().SetIsCollapsed();
    }
    GetViewAccessibility().SetDescription(status);
    SetTooltipText(name + u"\n" + status);
    SetImageModel(views::Button::STATE_NORMAL,
        listed.plan.held && listed.reading.icon
            ? ui::ImageModel::FromVectorIcon(*listed.reading.icon, listed.reading.icon_color, 32)
            : ui::ImageModel::FromVectorIcon(vector_icons::kDownloadIcon, kColorToolbarButtonIcon, 32));
    if (HasSafeFile(item) && FileType(item).starts_with("image/")) {
      DecodeDownloadImage(item->GetFullPath(), gfx::Size(44, 44),
                          base::BindOnce(&DownloadRow::ShowImage, weak_.GetWeakPtr()));
    }
  }
  void UpdateProgress(Item* item, const ListedDownload& listed) {
    if (tile_) return;
    const auto status = DownloadStatus(item, listed);
    SetText(ElideDownloadName(name_)+u"\n"+status);
    GetViewAccessibility().SetDescription(status);
    SetTooltipText(name_+u"\n"+status);
  }
 private:
  void ShowImage(const SkBitmap& bitmap) {
    if (bitmap.drawsNothing()) return;
    const float scale = (tile_ ? 120.f : 36.f) / std::max(bitmap.width(), bitmap.height());
    const gfx::Size size(std::max(1, int(bitmap.width() * scale)), std::max(1, int(bitmap.height() * scale)));
    auto image = gfx::ImageSkiaOperations::CreateResizedImage(
        gfx::ImageSkia::CreateFrom1xBitmap(bitmap), skia::ImageOperations::RESIZE_BEST, size);
    SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromImageSkia(image));
    if(tile_) {
      image_container_view()->SetBorder(views::CreateEmptyBorder(gfx::Insets(4)));
      image_container_view()->SetBackground(views::CreateRoundedRectBackground(SK_ColorWHITE,3));
    }
  }
  std::u16string name_;
  const bool tile_;
  DownloadRowMenu menu_;
  base::WeakPtrFactory<DownloadRow> weak_{this};
};
BEGIN_METADATA(DownloadRow)
END_METADATA

// What a download's entry shows now (crescent/download_choices.h).
DownloadEntryState StateOf(Item* item, const ListedDownload& listed, bool expanded) {
  return EntryStateOf(item, listed.reading, listed.plan, DownloadStatus(item, listed), HasSafeFile(item), expanded);
}

// One download in a list: its row, the × Chromium's popup would show, in the
// hover list the bin that takes a finished one off the list (while the pointer
// or the keyboard is on the entry), the popup's row button and, once its row is
// clicked, its warning.
class DownloadEntry : public views::View, public views::ViewObserver {
  METADATA_HEADER(DownloadEntry, views::View)
 public:
  enum class Kind { kRecent, kLibrary, kTile };
  // The row's click: the download, and what its row showed (crescent/download_choices.h ClickToRun).
  using Clicked = base::RepeatingCallback<void(const std::string& guid, DownloadRowClick shown)>;
  DownloadEntry(const DownloadOwner& owner, Item* item, const ListedDownload& listed, Kind kind, bool expanded, bool in_sidebar,
                Clicked clicked, base::RepeatingClosure close_list)
      : owner_(owner), guid_(item->GetGuid()), clicked_(std::move(clicked)),
        state_(StateOf(item, listed, expanded)) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical))
        ->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    auto* line = AddChildView(std::make_unique<views::View>());
    line_ = line;
    auto* layout = line->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    const auto pressed = base::BindRepeating(&DownloadEntry::Click, base::Unretained(this));
    if (kind == Kind::kRecent) {
      recent_ = line->AddChildView(std::make_unique<RecentDownloadRow>(owner, item, listed, expanded, in_sidebar, pressed));
      row_ = recent_;
    } else {
      library_ = line->AddChildView(std::make_unique<DownloadRow>(owner, item, listed, kind == Kind::kTile,
                                                                  expanded, pressed));
      row_ = library_;
    }
    layout->SetFlexForView(row_, 1);
    if (listed.plan.cancel) {
      cancel_ = line->AddChildView(std::make_unique<LibraryTextButton>(
          base::BindRepeating(&DownloadEntry::Cancel, base::Unretained(this)), u"×"));
      cancel_->SetFocusBehavior(FocusBehavior::ALWAYS);
      cancel_->GetViewAccessibility().SetName(u"Cancel download: " + DisplayName(item));
      cancel_->SetTooltipText(u"Cancel Download");
    }
    if (kind == Kind::kTile) return;
    if (recent_) {
      SetNotifyEnterExitOnChild(true);
      if (PlanDownloadMenu(listed.reading.facts, listed.plan).remove) {
        bin_ = line->AddChildView(std::make_unique<LibraryTextButton>(
            base::BindRepeating(&DownloadEntry::Remove, base::Unretained(this)), std::u16string()));
        bin_->SetImageModel(views::Button::STATE_NORMAL,
                            ui::ImageModel::FromVectorIcon(kTrashCanRefreshOldIcon, kColorToolbarButtonIcon, 18));
        bin_->SetFocusBehavior(FocusBehavior::ALWAYS);
        bin_->GetViewAccessibility().SetName(u"Remove from the list: " + DisplayName(item));
        // Its file stays (as with "Remove from Download History").
        bin_->SetTooltipText(u"Remove from List");
        bin_->SetVisible(false);
        for (views::View* watched : {row_.get(), static_cast<views::View*>(bin_)}) focus_.AddObservation(watched);
      }
    }
    // The choices of a held download go through its own Profile's popup.
    const Window choices = ChoiceWindow(owner);
    if (listed.plan.row_button) {
      choices_.push_back(AddChildView(CreateDownloadRowButton(choices, guid_, listed.reading, listed.plan)));
    }
    if (expanded && listed.plan.click == DownloadRowClick::kShowWarning) {
      warning_ = AddChildView(CreateDownloadWarning(choices, guid_, DisplayName(item), listed.reading, listed.plan,
                                                    std::move(close_list)));
      choices_.push_back(warning_.get());
    }
  }
  void AddedToWidget() override { guard_.Restart(); }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    ShowPointer();
  }
  void OnMouseEntered(const ui::MouseEvent&) override { ShowPointer(); }
  void OnMouseExited(const ui::MouseEvent&) override { ShowPointer(); }
  // views::ViewObserver: the keyboard came to the row or the bin, or left.
  void OnViewFocused(views::View*) override { ShowPointer(); }
  void OnViewBlurred(views::View*) override {
    // After the focus has moved: from the row to the bin, it stays.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&DownloadEntry::ShowPointer, weak_.GetWeakPtr()));
  }
  // Some of the entry is in view: its file's picture is wanted.
  void LoadPicture(Item* item) { if (recent_) recent_->LoadPictureOnce(item); }
  const std::string& guid() const { return guid_; }
  const DownloadOwner& owner() const { return owner_; }
  const DownloadEntryState& state() const { return state_; }
  views::View* row() { return row_; }
  views::View* warning() { return warning_; }
  void UpdateProgress(Item* item, const ListedDownload& listed) {
    if (recent_) recent_->UpdateProgress(item, listed);
    if (library_) library_->UpdateProgress(item, listed);
  }
  // Rows came, went or changed their height, so these may be under the pointer
  // now: their buttons wait again.
  void Moved() {
    guard_.Restart();
    for (views::View* choices : choices_) RestartDownloadChoices(choices);
    // Another entry may lie under the pointer now, which has not moved.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&DownloadEntry::ShowPointer, weak_.GetWeakPtr()));
  }
  // What a floating window over the list holds back here.
  void SetProtection(const DownloadProtection& protection) {
    row_->SetEnabled(!protection.row);
    if (cancel_) cancel_->SetEnabled(!protection.row);
    if (bin_) bin_->SetEnabled(!protection.row);
    for (views::View* choices : choices_) SetDownloadChoicesCovered(choices, protection.choices);
    guard_.SetCovered(protection.row);
  }

 private:
  void Click(const ui::Event& event) {
    if (!guard_.Ignores(event)) clicked_.Run(guid_, state_.plan.click);
  }
  void Cancel(const ui::Event& event) {
    if (guard_.Ignores(event)) return;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&DownloadAction, owner_, guid_, int(DownloadCommands::CANCEL)));
  }
  // Off the list and out of the history, as the menu's "Remove from Download History": the file stays.
  void Remove(const ui::Event& event) {
    if (guard_.Ignores(event)) return;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&DownloadAction, owner_, guid_, kRemoveHistory));
  }
  // The hover list's surface and bin while the pointer is on the entry (the bin for the keyboard, too).
  void ShowPointer() {
    if (!recent_ || !GetColorProvider()) return;
    const bool pointer = IsMouseHovered();
    line_->SetBackground(pointer ? views::CreateRoundedRectBackground(
                                       SkColorSetA(GetColorProvider()->GetColor(kColorToolbarButtonIcon), 24), 10)
                                 : nullptr);
    if (bin_) bin_->SetVisible(pointer || row_->HasFocus() || bin_->HasFocus());
  }
  const DownloadOwner owner_;
  const std::string guid_;
  const Clicked clicked_;
  const DownloadEntryState state_;
  DownloadChoiceGuard guard_;
  raw_ptr<views::View> row_ = nullptr;
  raw_ptr<RecentDownloadRow> recent_ = nullptr;
  raw_ptr<DownloadRow> library_ = nullptr;
  raw_ptr<views::View> line_ = nullptr;
  raw_ptr<views::Button> cancel_ = nullptr;
  raw_ptr<LibraryTextButton> bin_ = nullptr;
  raw_ptr<views::View> warning_ = nullptr;
  std::vector<raw_ptr<views::View, VectorExperimental>> choices_;
  base::ScopedMultiSourceObservation<views::View, views::ViewObserver> focus_{this};
  base::WeakPtrFactory<DownloadEntry> weak_{this};
};
BEGIN_METADATA(DownloadEntry)
END_METADATA

// The full list: the Library beside a docked sidebar, else the Downloads page
// (tabs on top, a hidden sidebar and a private window have no Library on screen).
// While a download waits for a choice that only the Downloads page still offers,
// that page: the Library draws its row without one.
void ShowAllDownloads(Window window) {
  if (!window) return;
  auto* view = BrowserView::GetBrowserViewForBrowser(window.get());
  if (view && view->ShouldDrawVerticalTabStrip() && !IsSidebarHidden(view) && CanUseArchive(window.get()) &&
      !ChoiceOnlyOnDownloadsPage(window->GetProfile()))
    ShowLibrary(window.get(), true);
  else
    chrome::ShowDownloads(window.get());  // Not the command, which may open this list.
  MarkDownloadsSeen(window->GetProfile());
}

// One Profile whose downloads a list shows: its manager, and the history the manager's saved downloads come from.
class ProfileDownloads : public DownloadHistory::Observer {
 public:
  explicit ProfileDownloads(Profile* profile)
      : profile_(profile->GetWeakPtr()), manager_(profile->GetDownloadManager()), key_(profile->GetPath().AsUTF8Unsafe()) {}
  ~ProfileDownloads() override {
    if (history_) history_->RemoveObserver(this);
  }
  Profile* profile() const { return profile_.get(); }
  content::DownloadManager* manager() const { return manager_; }
  // The Profile's directory: what the filter's Profile chips are kept by.
  const std::string& key() const { return key_; }
  void Watch(DownloadHistory* history) {
    history_ = history;
    if (history_) history_->AddObserver(this);
  }
  void OnHistoryQueryComplete() override {
    // Deleted/moved files aren't persisted as removed in download history.
    // Recheck only after its items exist, as Chromium's downloads page does.
    if (manager_) manager_->CheckForHistoryFilesRemoval();
  }
  void OnDownloadHistoryDestroyed() override {
    if (history_) history_->RemoveObserver(this);
    history_ = nullptr;
  }

 private:
  base::WeakPtr<Profile> profile_;
  raw_ptr<content::DownloadManager> manager_;
  raw_ptr<DownloadHistory> history_ = nullptr;
  const std::string key_;
};
// The Profiles whose downloads the Downloads page lists: the window's own, and unless that is a private window (whose downloads are its own),
// every other loaded Profile that is a regular one and not hidden (an import in progress, or one being removed), in the order of the Profile list.
std::vector<Profile*> DownloadProfiles(Profile* own) {
  std::vector<Profile*> profiles{own};
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager || own->IsOffTheRecord()) return profiles;
  for (auto* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
    Profile* loaded = entry->IsOmitted() ? nullptr : manager->GetProfileByPath(entry->GetPath());
    if (loaded && loaded != own && loaded->IsRegularProfile()) profiles.push_back(loaded);
  }
  return profiles;
}
// A Profile's chip in the filter, as the Spaces page's Profile chip shows it: its emoji, then its name (cut when long); `name` is the whole name.
struct DownloadProfileChip {
  std::string key;
  std::u16string text, name;
  bool operator==(const DownloadProfileChip&) const = default;
};
DownloadProfileChip ProfileChipOf(const ProfileDownloads& source) {
  Profile* profile = source.profile();
  const std::u16string emoji = base::UTF8ToUTF16(profile->GetPrefs()->GetString(kProfileEmojiPref));
  const std::u16string name = LocalProfileDisplayName(profile);
  return {source.key(), (emoji.empty() ? u"" : emoji + u" ") + ShortProfileName(name), name};
}
class DownloadsView;
// The Downloads pages alive now: a Library page that is built again in place (the page you are on, chosen again) makes the new view while the old one
// is still shown, and the new one starts with the filters the old one had.
std::vector<DownloadsView*>& LiveDownloadPages() {
  static base::NoDestructor<std::vector<DownloadsView*>> pages;
  return *pages;
}

class DownloadsView : public views::View, public views::TextfieldController,
    public content::DownloadManager::Observer, public Item::Observer,
    public PictureInPictureOcclusionObserver {
  METADATA_HEADER(DownloadsView, views::View)
 public:
  // `compact` is the download buttons' hover list, as in Dia: a search field
  // and a filter, then the downloads by day, newest first; `in_sidebar` says it
  // is a part of the sidebar and no bubble of its own. `pin` keeps that list
  // open while a warning in it is read or its search is used, and `close`
  // closes it.
  DownloadsView(BrowserWindowInterface* browser, bool compact,
                base::RepeatingClosure entered = {}, base::RepeatingClosure exited = {}, bool media = false,
                bool in_sidebar = false, base::RepeatingClosure pin = {}, base::RepeatingClosure close = {})
      : window_(browser->GetWeakPtr()), compact_(compact), media_(media), page_(!compact && !media),
        in_window_(compact && in_sidebar),
        entered_(entered), exited_(exited), pin_(pin), close_(close) {
    SetNotifyEnterExitOnChild(true);
    if (page_) {
      // The filters (and whether their panel is open) of the page this one replaces in place stay.
      for (DownloadsView* old : LiveDownloadPages()) {
        if (old->window_.get() != browser) continue;
        filter_ = old->filter_;
        filters_open_ = old->filters_open_;
      }
      LiveDownloadPages().push_back(this);
    }
    if (!media_) keyboard_ = std::make_unique<LibraryKeyboardWatch>(this);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(8, 8), 6));
    {
      auto* header=AddChildView(std::make_unique<views::View>());
      auto* header_layout=header->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),6));
      search_ = header->AddChildView(std::make_unique<LibrarySearchField>());
      header_layout->SetFlexForView(search_,1);
      if(!media_) {
        filter_button_=header->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&DownloadsView::ToggleFilters,weak_.GetWeakPtr()),compact ? std::u16string() : ArchiveFilterButtonText(0)));
        // Focusable even without full keyboard access (macOS): Esc and the return of focus from the panel need it.
        filter_button_->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
        UseLibraryRing(filter_button_,10,keyboard_->GetWeakPtr());
        filter_button_->SetImageModel(views::Button::STATE_NORMAL,ui::ImageModel::FromVectorIcon(vector_icons::kFilterOldIcon,kColorToolbarButtonIcon,18));
      }
      search_->GetViewAccessibility().SetName(media_ ? u"Search Media" : u"Search Downloads");
      search_->SetPlaceholderText(media_ ? u"Search Media…" : compact ? u"Search" : u"Search Downloads…");
      search_->set_controller(this);
      search_->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
    }
    auto scroll = std::make_unique<views::ScrollView>();
    crescent::UseSubtleScrollBars(scroll.get());
    scroll->SetBackgroundColor(std::nullopt);
    scroll->ClipHeightTo(0, compact ? RowsHeight() : 2000);
    // As wide as the sidebar and never wider.
    if (in_window_) scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
    auto rows = std::make_unique<views::View>();
    rows->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), compact ? 2 : 4));
    if (!media_) {
      // The filter panel and the rows share the one scroller.
      auto content = std::make_unique<views::View>();
      content->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 8));
      BuildFilterPanel(content.get());
      rows_ = content->AddChildView(std::move(rows));
      scroll->SetContents(std::move(content));
    } else {
      rows_ = scroll->SetContents(std::move(rows));
    }
    scroll_ = AddChildView(std::move(scroll));
    layout->SetFlexForView(scroll_, 1);
    // A warning scrolled into view starts its clock then.
    scrolled_ = scroll_->AddContentsScrolledCallback(base::BindRepeating(&DownloadsView::NoteShownWarnings, base::Unretained(this)));
    if (compact) {
      footer_ = AddChildView(std::make_unique<views::BoxLayoutView>());
      footer_->SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
      auto* all = footer_->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating([](Window window) {
        if (window) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
            base::BindOnce(&ShowAllDownloads, window));
      }, window_), u"All Downloads"));
      all->SetFocusBehavior(FocusBehavior::ALWAYS);
      all->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      footer_->SetFlexForView(all, 1);
      // As tall as its rows (the bubble follows them).
      if (!in_window_) layout->set_minimum_cross_axis_size(kRecentWidth);
    }
    AddSource(browser->GetProfile());
    if (page_) {
      // The Downloads page lists every loaded Profile's downloads: one loaded or unloaded while it is open comes or goes.
      SyncSources();
      profile_changes_ = std::make_unique<LibraryProfileObserver>(base::BindRepeating(&DownloadsView::ProfilesChanged, weak_.GetWeakPtr()));
    }
    Rebuild();
  }
  ~DownloadsView() override {
    std::erase(LiveDownloadPages(), this);
    for (const auto& [item, source] : observed_) item->RemoveObserver(this);
    for (const auto& source : sources_)
      if (source->manager()) source->manager()->RemoveObserver(this);
  }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    if (panel_) panel_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(GetColorProvider()->GetColor(kColorToolbarButtonIcon), 16), 12));
    // The hover list's groups (and its "nothing here") in the new colours.
    if (compact_) {
      for (views::View* child : rows_->children())
        if (auto* label = views::AsViewClass<views::Label>(child)) label->SetEnabledColor(QuietInk(this));
    }
  }
  // Esc folds an open filter panel (before the Library sees it).
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    if (event.key_code() == ui::VKEY_ESCAPE && filters_open_) {
      SetFiltersOpen(false);
      return true;
    }
    return views::View::OnKeyPressed(event);
  }
  void AddedToWidget() override {
    views::View::AddedToWidget();
    // Covers the list: its buttons can't be pressed through it.
    covered_by_picture_.Observe(GetWidget());
    NoteShownWarnings();
  }
  void VisibilityChanged(views::View*, bool visible) override {
    if (visible) NoteShownWarnings();
  }
  // Whether this is the Library's Downloads page, on screen, with `item` on it.
  bool ShowsOnDownloadsPage(Item* item) const {
    return !compact_ && !media_ && IsDrawn() && !item->IsTransient() && Matches(item);
  }
  // The hover list's last line, at its other end: what the button opens and its
  // key. A sidebar too narrow for it goes without.
  void SetFooterTip(std::unique_ptr<views::View> tip) {
    if (footer_) tip_ = footer_->AddChildView(std::move(tip));
  }
  // Something is looked for: the list keeps its height while the rows get fewer.
  bool Narrowed() const { return compact_ && (filter_.count() > 0 || filters_open_ || !search_->GetText().empty()); }
  // Escape is the filter panel's first, while the keyboard is in this list.
  bool TakesEscape() const {
    return filters_open_ && GetFocusManager() && Contains(GetFocusManager()->GetFocusedView());
  }
  // views::View:
  void Layout(PassKey) override {
    if (tip_) {
      const int all = footer_->children().front()->GetPreferredSize().width();
      tip_->SetVisible(all + tip_->GetPreferredSize().width() <= width() - 16);
    }
    LayoutSuperclass<views::View>(this);
  }
  // A floating window lies over this list's window, or no longer does. One may
  // move about the browser window without changing that, so the Library looks at
  // where it is while there is one.
  void OnOcclusionStateChanged(bool occluded) override {
    covered_ = occluded;
    if (covered_ && !OwnWindow()) {
      coverage_.Start(FROM_HERE, base::Milliseconds(200),
                      base::BindRepeating(&DownloadsView::Protect, base::Unretained(this)));
    } else {
      coverage_.Stop();
    }
    Protect();
  }
  // Opened by a press on its button: ready to be searched, as Dia's.
  void FocusSearch() { search_->RequestFocus(); }
  // The row the keyboard starts on: the newest waiting for a choice, else the
  // newest of all.
  views::View* RowToFocus() {
    DownloadEntry* chosen = nullptr;
    for (views::View* child : rows_->children()) {
      auto* entry = views::AsViewClass<DownloadEntry>(child);
      if (!entry) continue;
      const bool waits = entry->state().plan.needs_choice;
      // The newest is first.
      if (!chosen || (waits && !chosen->state().plan.needs_choice)) chosen = entry;
    }
    return chosen ? chosen->row() : nullptr;
  }
  void OnMouseEntered(const ui::MouseEvent&) override { if (entered_) entered_.Run(); }
  void OnMouseExited(const ui::MouseEvent&) override { if (exited_) exited_.Run(); }
  void ContentsChanged(views::Textfield*, const std::u16string&) override {
    if (pin_) pin_.Run();
    Schedule();
  }
  // A click into the hover list's search: the list stays, wherever the pointer goes meanwhile.
  bool HandleMouseEvent(views::Textfield*, const ui::MouseEvent& event) override {
    if (event.type() == ui::EventType::kMousePressed && pin_) pin_.Run();
    return false;
  }
  void OnDownloadCreated(content::DownloadManager* manager, Item* item) override {
    if (ProfileDownloads* source = SourceOfManager(manager)) Observe(item, source);
    Schedule();
  }
  void OnManagerInitialized() override { Schedule(); }
  // A Profile's manager is shut down with the Profile: its downloads and its chip leave the list.
  void ManagerGoingDown(content::DownloadManager* manager) override {
    if (ProfileDownloads* source = SourceOfManager(manager)) RemoveSource(source);
    Schedule();
  }
  void OnDownloadUpdated(Item* item) override {
    // Keep the accessible row and Cancel button stable during progress events.
    // Rebuild only when what the entry shows changes.
    auto it = entries_.find(item->GetGuid());
    if (it != entries_.end()) {
      const ListedDownload listed = ReadListed(item);
      if (StateOf(item, listed, expanded_.contains(item->GetGuid())) == it->second->state()) {
        if (item->GetState() == Item::IN_PROGRESS) it->second->UpdateProgress(item, listed);
        return;
      }
    }
    Schedule();
  }
  void OnDownloadRemoved(Item* item) override {
    observed_.erase(item); item->RemoveObserver(this); Schedule();
  }
  void OnDownloadDestroyed(Item* item) override { observed_.erase(item); Schedule(); }

 private:
  // Starts listing `profile`'s downloads. Chromium loads persisted downloads lazily: subscribe before requesting history so asynchronous
  // creation notifications populate either surface.
  void AddSource(Profile* profile) {
    auto source = std::make_unique<ProfileDownloads>(profile);
    content::DownloadManager* manager = source->manager();
    manager->AddObserver(this);
    download::SimpleDownloadManager::DownloadVector items;
    manager->GetAllDownloads(&items);
    for (const auto& item : items) Observe(item.get(), source.get());
    if (auto* service = DownloadCoreServiceFactory::GetForBrowserContext(profile)) {
      service->InitializeHistory(compact_ ? DownloadCoreService::DownloadHistoryLoadTrigger::kDownloadBubble
                                          : DownloadCoreService::DownloadHistoryLoadTrigger::kDownloadsPage);
      source->Watch(service->GetDownloadHistory());
    }
    sources_.push_back(std::move(source));
  }
  // Stops listing a Profile's downloads (its manager is going down, or the Profile is not listed any more).
  void RemoveSource(ProfileDownloads* source) {
    std::erase_if(observed_, [&](const auto& entry) {
      if (entry.second != source) return false;
      entry.first->RemoveObserver(this);
      return true;
    });
    if (source->manager()) source->manager()->RemoveObserver(this);
    std::erase_if(sources_, [source](const auto& other) { return other.get() == source; });
  }
  ProfileDownloads* SourceOfManager(content::DownloadManager* manager) const {
    for (const auto& source : sources_)
      if (source->manager() == manager) return source.get();
    return nullptr;
  }
  // The sources follow the Profiles the page lists (DownloadProfiles); the window's own stays.
  void SyncSources() {
    if (!page_ || !window_) return;
    const std::vector<Profile*> wanted = DownloadProfiles(window_->GetProfile());
    std::vector<ProfileDownloads*> gone;
    for (const auto& source : sources_)
      if (source->profile() != window_->GetProfile() && (!source->profile() || std::ranges::find(wanted, source->profile()) == wanted.end())) gone.push_back(source.get());
    for (ProfileDownloads* source : gone) RemoveSource(source);
    for (Profile* profile : wanted) {
      if (!std::ranges::any_of(sources_, [profile](const auto& source) { return source->profile() == profile; })) AddSource(profile);
    }
  }
  // A Profile came, went or changed (its name, its emoji): the sources and the chips follow, once the change is over.
  void ProfilesChanged() {
    if (profiles_queued_) return;
    profiles_queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&DownloadsView::RefreshProfiles, weak_.GetWeakPtr()));
  }
  void RefreshProfiles() {
    profiles_queued_ = false;
    SyncSources();
    Schedule();
  }
  void Observe(Item* item, ProfileDownloads* source) { if (observed_.emplace(item, source).second) item->AddObserver(this); }
  // Whether `item` is held for a choice that cannot be pressed here: it is of another Profile that has no window, and its choices go through
  // that Profile's popup. It is not listed (it is again when the Profile has a window).
  bool ChoicesOutOfReach(Item* item) const {
    const DownloadOwner owner = OwnerFor(item);
    return window_ && owner.profile.get() != window_->GetProfile() && ReadListed(item).plan.held && !ChoiceWindow(owner);
  }
  // Who holds `item`: the window of this list and the Profile the download is of.
  DownloadOwner OwnerFor(Item* item) const {
    auto it = observed_.find(item);
    Profile* profile = it != observed_.end() ? it->second->profile() : nullptr;
    return {window_, profile ? profile->GetWeakPtr() : base::WeakPtr<Profile>()};
  }
  // Holds back what a floating window lies over (crescent/download_choices.h).
  void Protect() {
    for (auto& [guid, entry] : entries_) {
      entry->SetProtection(ProtectFromFloatingWindow(OwnWindow(), covered_,
                                                     covered_ && IsUnderFloatingWindow(entry)));
    }
  }
  // Whether this list's page, filter and search take `item`.
  bool Matches(Item* item) const {
    const auto mime=FileType(item);
    if (media_ && (!HasSafeFile(item) || !(mime.starts_with("image/") || mime.starts_with("video/")))) return false;
    if (!media_) {
      auto source = observed_.find(item);
      if (!DownloadFilterKeeps(filter_, source != observed_.end() ? source->second->key() : std::string(), mime, FileExtension(item),
                               item->GetState() == Item::IN_PROGRESS))
        return false;
    }
    const std::u16string wanted = base::i18n::ToLower(search_->GetText());
    return base::i18n::ToLower(DisplayName(item)).find(wanted) != std::u16string::npos ||
           // The hover list's rows say the site too.
           (compact_ && DownloadSite(item).find(wanted) != std::u16string::npos);
  }
  // The panel that unfolds under the search field (Filter, Done, Esc), as the Archived Tabs page has: a title with Done, and a row of chips
  // for each question. The chips of "Profiles" follow the Profiles that have downloads (RefreshProfileChips).
  void BuildFilterPanel(views::View* parent) {
    panel_ = parent->AddChildView(std::make_unique<views::View>());
    panel_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(10, 12), 8));
    panel_->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    panel_->GetViewAccessibility().SetName(u"Filter Downloads");
    AddLibraryFilterTitle(panel_, u"Filter Downloads", base::BindRepeating(&DownloadsView::FoldFilters, weak_.GetWeakPtr()), keyboard_->GetWeakPtr());
    profiles_chips_ = AddLibraryFilterSection(panel_, u"Profiles");
    SetLibraryFilterSectionVisible(profiles_chips_, false);
    auto* types = AddLibraryFilterSection(panel_, u"File Types");
    const std::pair<DownloadFileType, const char16_t*> kinds[] = {
        {DownloadFileType::kImages, u"Images"}, {DownloadFileType::kVideos, u"Videos"}, {DownloadFileType::kAudio, u"Audio"},
        {DownloadFileType::kDocuments, u"Documents"}, {DownloadFileType::kArchives, u"Archives"}};
    for (const auto& [type, name] : kinds) {
      auto* chip = types->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_->GetWeakPtr(), name, name, filter_.types.contains(type),
          base::BindRepeating(&DownloadsView::SetTypeChip, weak_.GetWeakPtr(), type)));
      if (!first_type_chip_) first_type_chip_ = chip;
    }
    AddLibraryFilterSection(panel_, u"Status")->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_->GetWeakPtr(), u"In Progress", u"In Progress", filter_.in_progress,
        base::BindRepeating(&DownloadsView::SetInProgressChip, weak_.GetWeakPtr())));
    panel_->SetVisible(filters_open_);
    UpdateFilterButton();
  }
  // The chips of "Profiles": a Profile each (its emoji, then its name), for the Profiles that have downloads among `shown` (which no filter has
  // taken any from). A chip that stays keeps its view (and the keyboard focus on it) while its name changes; a Profile that came gets a chip, one
  // that went loses it and leaves the filter. With fewer than two Profiles the row is not there (and no Profile is filtered).
  void RefreshProfileChips(const std::vector<Item*>& shown) {
    std::vector<DownloadProfileChip> chips;
    for (const auto& source : sources_) {
      if (!source->profile() || !std::ranges::any_of(shown, [&](Item* item) { auto it = observed_.find(item); return it != observed_.end() && it->second == source.get(); })) continue;
      chips.push_back(ProfileChipOf(*source));
    }
    if (chips.size() < 2) chips.clear();
    std::erase_if(filter_.profiles, [&](const std::string& key) { return !std::ranges::any_of(chips, [&](const DownloadProfileChip& chip) { return chip.key == key; }); });
    if (chips == profile_chips_) {
      UpdateFilterButton();
      return;
    }
    profile_chips_ = std::move(chips);
    views::View* row = profiles_chips_;
    // The chips of Profiles that are gone go; if one had the keyboard, a control that stays gets it.
    bool lost_focus = false;
    for (auto it = profile_views_.begin(); it != profile_views_.end();) {
      if (std::ranges::any_of(profile_chips_, [&](const DownloadProfileChip& chip) { return chip.key == it->first; })) {
        ++it;
        continue;
      }
      lost_focus = lost_focus || it->second->HasFocus();
      // The chip goes when this owner does, after the list stops pointing at it.
      std::unique_ptr<LibraryFilterChip> gone = row->RemoveChildViewT(it->second.get());
      it = profile_views_.erase(it);
    }
    for (size_t i = 0; i < profile_chips_.size(); ++i) {
      const DownloadProfileChip& profile = profile_chips_[i];
      auto found = std::ranges::find(profile_views_, profile.key, &std::pair<std::string, raw_ptr<LibraryFilterChip>>::first);
      LibraryFilterChip* chip;
      if (found != profile_views_.end()) {
        chip = found->second;
        chip->SetLook(profile.text, profile.name);
      } else {
        chip = row->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_->GetWeakPtr(), profile.text, profile.name, filter_.profiles.contains(profile.key),
            base::BindRepeating(&DownloadsView::SetProfileChip, weak_.GetWeakPtr(), profile.key)));
        profile_views_.emplace_back(profile.key, chip);
      }
      row->ReorderChildView(chip, i);
    }
    SetLibraryFilterSectionVisible(profiles_chips_, !profile_chips_.empty());
    if (lost_focus && first_type_chip_) first_type_chip_->RequestFocus();
    UpdateFilterButton();
  }
  // The chip the keyboard goes to when the panel opens: the first of the rows shown.
  views::View* FirstChip() {
    if (profile_views_.empty() || !profiles_chips_->GetVisible()) return first_type_chip_.get();
    return profiles_chips_->children().front().get();
  }
  void SetProfileChip(std::string key, bool on) {
    if (on) filter_.profiles.insert(key);
    else filter_.profiles.erase(key);
    FilterChanged();
  }
  void SetTypeChip(DownloadFileType type, bool on) {
    if (on) filter_.types.insert(type);
    else filter_.types.erase(type);
    FilterChanged();
  }
  void SetInProgressChip(bool on) {
    filter_.in_progress = on;
    FilterChanged();
  }
  void FilterChanged() {
    UpdateFilterButton();
    Schedule();
  }
  // The Filter button shows the panel (selected while it is open) and, folded, that chips are on (selected, with their number).
  void UpdateFilterButton() {
    if (!filter_button_) return;
    const size_t on = filter_.count();
    filter_button_->SetText(!compact_ ? ArchiveFilterButtonText(on) : on ? base::NumberToString16(on) : std::u16string());
    filter_button_->SetSelected(filters_open_ || on > 0);
    filter_button_->GetViewAccessibility().SetName(on ? u"Filter Downloads, " + base::NumberToString16(on) + u" on" : u"Filter Downloads");
    if (filters_open_) filter_button_->GetViewAccessibility().SetIsExpanded();
    else filter_button_->GetViewAccessibility().SetIsCollapsed();
  }
  void ToggleFilters() { SetFiltersOpen(!filters_open_); }
  void FoldFilters() { SetFiltersOpen(false); }
  void SetFiltersOpen(bool open) {
    if (open == filters_open_) return;
    filters_open_ = open;
    panel_->SetVisible(open);
    UpdateFilterButton();
    InvalidateLayout();
    if (compact_) PreferredSizeChanged();
    if (open && pin_) pin_.Run();
    // Opened, the keyboard goes into the panel (so Esc reaches this view, also after a click with the mouse); folded, back to the Filter button.
    if (open) FirstChip()->RequestFocus();
    else filter_button_->RequestFocus();
  }
  void Schedule() {
    if (queued_) return;
    queued_ = true;
    refresh_.Start(FROM_HERE, base::Milliseconds(200),
        base::BindOnce(&DownloadsView::Rebuild, weak_.GetWeakPtr()));
  }
  // A row's click, after it returns: its warning opens or closes, its file
  // opens, or the Downloads page does (crescent/download_choices.h).
  void ClickRow(const std::string& guid, DownloadRowClick shown) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&DownloadsView::Clicked, weak_.GetWeakPtr(), guid, shown));
  }
  void Clicked(const std::string& guid, DownloadRowClick shown) {
    // The download's own Profile (the row may have been made again since the click, with the same owner).
    auto entry = entries_.find(guid);
    if (entry == entries_.end()) return;
    const DownloadOwner owner = entry->second->owner();
    Item* item = FindDownload(owner, guid);
    if (!item) return;
    const ListedDownload listed = ReadListed(item);
    // What the row showed when it was pressed, and only that (the row may be up to a refresh behind the download).
    const DownloadRowClick click = ClickToRun(shown, listed.plan.click);
    if (click != listed.plan.click) {
      Rebuild();
      return;
    }
    if (listed.plan.click == DownloadRowClick::kOpen) {
      DownloadAction(owner, guid, int(DownloadCommands::OPEN_WHEN_COMPLETE));
      return;
    }
    if (listed.plan.click == DownloadRowClick::kShowDownloadsPage) {
      // The hover list goes first (it is this view's own bubble).
      const Window window = window_;
      if (close_) close_.Run();
      if (window) chrome::ShowDownloads(window.get());
      return;
    }
    if (listed.plan.click != DownloadRowClick::kShowWarning) return;
    if (!expanded_.erase(guid)) {
      expanded_.insert(guid);
      reveal_ = guid;
      DownloadItemWarningData::AddWarningActionEvent(item, DownloadItemWarningData::WarningSurface::BUBBLE_MAINPAGE,
                                                     DownloadItemWarningData::WarningAction::OPEN_SUBPAGE);
      if (pin_) pin_.Run();
      GetViewAccessibility().AnnounceText(listed.reading.summary);
    }
    Rebuild();
  }
  void Rebuild() {
  TRACE_EVENT0("views", "Crescent.Library.DownloadsRebuild");
    queued_ = false;
    // Don't destroy a row while its native context menu is open.
    if (download_menu_depth || views::MenuController::GetActiveInstance()) { Schedule(); return; }
    // The download the keyboard is on, if any.
    std::string focused;
    views::View* focus = GetFocusManager() ? GetFocusManager()->GetFocusedView() : nullptr;
    for (auto& [guid, entry] : entries_) {
      if (focus && entry->Contains(focus)) focused = guid;
    }
    std::vector<Item*> listed;
    if (window_) {
      std::vector<Item*> items;
      for (const auto& [item, source] : observed_) items.push_back(item);
      std::sort(items.begin(), items.end(), [](Item* a, Item* b) {
        return a->GetStartTime() > b->GetStartTime();
      });
      std::vector<Item*> shown;
      for (auto* item : items) {
        if (item->IsTransient()) continue;
        if (item->GetState() == Item::CANCELLED) {
          base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
            base::BindOnce([](DownloadOwner owner,std::string guid) {
              auto* item=FindDownload(owner,guid); if(item && item->GetState()==Item::CANCELLED) item->Remove();
            },OwnerFor(item),item->GetGuid()));
          continue;
        }
        if (ChoicesOutOfReach(item)) continue;
        shown.push_back(item);
      }
      // The Profile chips follow the Profiles that have downloads (before the filter takes some of them).
      if (page_) RefreshProfileChips(shown);
      for (auto* item : shown)
        if (Matches(item)) listed.push_back(item);
    }
    // The hover list: the newest, with every unfinished download
    // (crescent/download_indicator_policy.h).
    if (compact_) {
      std::vector<bool> under_way;
      for (auto* item : listed) under_way.push_back(item->GetState() == Item::IN_PROGRESS);
      std::vector<Item*> shown;
      for (size_t i : RecentDownloadRows(under_way)) shown.push_back(listed[i]);
      listed.swap(shown);
    }
    const std::vector<std::string> before = std::exchange(shown_ids_, {});
    for (auto* item : listed) shown_ids_.push_back(item->GetGuid());
    bool moved = before != shown_ids_;
    // Media tiles are all made again; list entries that show the same stay.
    auto kept = std::move(entries_);
    entries_.clear();
    if (media_) {
      kept.clear();
      rows_->RemoveAllChildViews();
    }
    std::map<std::string, DownloadEntry*> now;
    size_t position = 0;
    size_t count = 0;
    std::u16string previous_day;
    views::View* tile_row = nullptr;
    views::BoxLayout* tile_layout = nullptr;
    const auto kind = compact_ ? DownloadEntry::Kind::kRecent
                      : media_ ? DownloadEntry::Kind::kTile : DownloadEntry::Kind::kLibrary;
    for (auto* item : listed) {
      const std::string guid = item->GetGuid();
      if (compact_) {
        const std::u16string_view day = DownloadGroupName(StartedToday(item));
        if (day != previous_day) {
          auto* heading = rows_->AddChildViewAt(std::make_unique<views::Label>(std::u16string(day)), position++);
          heading->SetHorizontalAlignment(gfx::ALIGN_LEFT);
          heading->SetSubpixelRenderingEnabled(false);
          heading->SetFontList(heading->font_list().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
          heading->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(previous_day.empty() ? 6 : 12, 8, 4, 8)));
          heading->GetViewAccessibility().SetRole(ax::mojom::Role::kHeading);
          if (GetColorProvider()) heading->SetEnabledColor(QuietInk(this));
          previous_day = day;
        }
      } else if (!media_) {
        const auto day = StartedToday(item) ? u"Today" : base::TimeFormatShortDate(item->GetStartTime());
        if (day != previous_day) {
          auto* heading=rows_->AddChildViewAt(std::make_unique<views::Label>(day), position++);
          heading->SetHorizontalAlignment(gfx::ALIGN_LEFT);heading->SetSubpixelRenderingEnabled(false);
          heading->SetFontList(heading->font_list().DeriveWithWeight(gfx::Font::Weight::BOLD));
          heading->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(12,8)));previous_day=day;
        }
      }
      const ListedDownload read = ReadListed(item);
      if (read.plan.click != DownloadRowClick::kShowWarning) expanded_.erase(guid);
      const bool expanded = expanded_.contains(guid);
      DownloadEntry* entry = nullptr;
      if (auto it = kept.find(guid); it != kept.end() && it->second->state() == StateOf(item, read, expanded)) {
        entry = it->second;
        rows_->ReorderChildView(entry, position++);
      } else {
        auto made = std::make_unique<DownloadEntry>(OwnerFor(item), item, read, kind, expanded, in_window_,
            base::BindRepeating(&DownloadsView::ClickRow, base::Unretained(this)), close_);
        if (media_) {
          if(count%2==0) {
            tile_row=rows_->AddChildView(std::make_unique<views::View>());
            tile_layout=tile_row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),12));
          }
          made->SetPreferredSize(gfx::Size(144,150));
          entry = tile_row->AddChildView(std::move(made));
          tile_layout->SetFlexForView(entry,1);
        } else {
          entry = rows_->AddChildViewAt(std::move(made), position++);
        }
        moved = true;
      }
      now[guid] = entry;
      ++count;
    }
    // What is left below is gone or was made again.
    kept.clear();
    if (!media_) {
      while (rows_->children().size() > position) rows_->RemoveChildViewT(rows_->children().back());
    }
    entries_.insert(now.begin(), now.end());
    if (moved) {
      for (auto& [guid, entry] : entries_) entry->Moved();
    }
    Protect();
    if(media_ && count%2 && tile_row) {
      auto* spacer=tile_row->AddChildView(std::make_unique<views::View>());
      spacer->SetPreferredSize(gfx::Size(144,150));tile_layout->SetFlexForView(spacer,1);
    }
    if (rows_->children().empty()) {
      auto* label = rows_->AddChildView(std::make_unique<views::Label>(
          filter_.count() || !search_->GetText().empty() ? u"No matching downloads." : u"No recent downloads"));
      label->SetSubpixelRenderingEnabled(false);
      if (compact_) {
        label->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(16, 8)));
        if (GetColorProvider()) label->SetEnabledColor(QuietInk(this));
      }
    }
    // An open warning gets room to show whole.
    if (compact_) scroll_->ClipHeightTo(0, RowsHeight());
    PreferredSizeChanged();
    InvalidateLayout();
    // A download made again keeps the keyboard on its row, never on another of
    // its buttons; one that left hands it to the next row.
    if (!focused.empty() && GetFocusManager()) {
      auto it = entries_.find(focused);
      if (it == entries_.end()) {
        if (views::View* row = RowToFocus()) row->RequestFocus();
      } else if (!it->second->Contains(GetFocusManager()->GetFocusedView())) {
        it->second->row()->RequestFocus();
      }
    }
    NoteShownWarnings();
    // Again once the rows have their places (a row's visible bounds are read from its layout).
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&DownloadsView::NoteShownRows, weak_.GetWeakPtr()));
    // An unanswered warning leaves the list after Chromium's five minutes.
    if (std::ranges::any_of(entries_, [](const auto& entry) { return entry.second->state().plan.needs_choice; }))
      expiry_.Start(FROM_HERE, base::Seconds(10), base::BindOnce(&DownloadsView::Schedule, weak_.GetWeakPtr()));
    // A warning just opened comes into view, after the list has taken its new size.
    if (!reveal_.empty()) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE,
          base::BindOnce(&DownloadsView::Reveal, weak_.GetWeakPtr(), std::exchange(reveal_, {})),
          base::Milliseconds(50));
    }
  }
  void Reveal(const std::string& warning) {
    if (!GetWidget() || rows_->children().empty()) return;
    GetWidget()->LayoutRootViewIfNecessary();
    if (auto it = entries_.find(warning); it != entries_.end()) it->second->ScrollViewToVisible();
  }
  // How tall the hover list's rows get before they scroll.
  int RowsHeight() const { return in_window_ ? kListHeightInSidebar : expanded_.empty() ? kListHeight : kListHeightWithWarning; }
  // Once the rows made just now have their places.
  void NoteShownRows() {
    if (!GetWidget()) return;
    GetWidget()->LayoutRootViewIfNecessary();
    // The Library's page is a look at the downloads; the hover list is one once
    // it closes (LibraryButton).
    if (page_ && window_ && IsDrawn()) MarkDownloadsSeen(window_->GetProfile());
    NoteShownWarnings();
  }
  // The rows in view: their files' pictures are read, and the held downloads in
  // front of the person start Chromium's clock for an unanswered warning, once
  // each.
  void NoteShownWarnings() {
    if (!GetWidget()) return;
    if (compact_ && IsDrawn()) {
      for (auto& [guid, entry] : entries_) {
        if (entry->GetVisibleBounds().IsEmpty()) continue;
        if (Item* item = FindDownload(entry->owner(), guid)) entry->LoadPicture(item);
      }
    }
    // The Library (and the list in the sidebar) is part of the window: nothing
    // on it is seen while its sidebar or the window is out of sight.
    if (!OwnWindow() && (!IsDrawn() || !GetWidget()->IsVisible() || GetWidget()->IsMinimized())) return;
    for (auto& [guid, entry] : entries_) {
      // Only a row inside the viewport: one below the fold waits until it is scrolled to (this runs again as the list scrolls and after each layout).
      if (!WarningClockStarts(entry->state().plan.held, entry->state().facts.offered, entry->GetVisibleBounds().height()) ||
          !shown_warnings_.insert(guid).second)
        continue;
      // In front of the person in a window of the Profile the download is of (its popup's clock).
      if (Item* item = FindDownload(entry->owner(), guid))
        if (Window popup = ChoiceWindow(entry->owner())) NoteDownloadWarningShownIn(popup.get(), item);
    }
  }
  // A list in a bubble of its own: the hover list, unless it is in the sidebar.
  bool OwnWindow() const { return compact_ && !in_window_; }
  Window window_;
  const bool compact_, media_;
  const bool page_;  // The Library's Downloads page: no hover list, no Media.
  const bool in_window_;  // The hover list inside the sidebar: part of the browser window, as the Library is.
  raw_ptr<views::BoxLayoutView> footer_ = nullptr;  // The hover list's last line: All Downloads,
  raw_ptr<views::View> tip_ = nullptr;              // and SetFooterTip.
  base::RepeatingClosure entered_, exited_, pin_, close_;
  std::vector<std::unique_ptr<ProfileDownloads>> sources_;  // the Profiles listed; the window's own first
  std::map<raw_ptr<Item>, raw_ptr<ProfileDownloads>> observed_;  // every download listed, and the Profile it is of
  std::unique_ptr<LibraryProfileObserver> profile_changes_;
  bool profiles_queued_ = false;
  std::map<std::string,raw_ptr<DownloadEntry>> entries_;
  std::set<std::string> expanded_;        // Rows whose warning is open.
  std::set<std::string> shown_warnings_;  // Held rows already shown.
  std::vector<std::string> shown_ids_;    // The rows last listed.
  std::string reveal_;                    // The warning just opened.
  bool covered_ = false;
  ScopedPictureInPictureOcclusionObservation covered_by_picture_{this};
  raw_ptr<views::Textfield> search_ = nullptr;
  raw_ptr<views::View> rows_;
  raw_ptr<views::ScrollView> scroll_ = nullptr;
  base::CallbackListSubscription scrolled_;
  // The filter panel: what is on, whether it is unfolded, and its views.
  DownloadFilter filter_;
  bool filters_open_ = false;
  raw_ptr<LibraryTextButton> filter_button_=nullptr;
  raw_ptr<views::View> panel_ = nullptr;
  raw_ptr<LibraryChipWrap> profiles_chips_ = nullptr;         // "Profiles", while more than one Profile has downloads
  std::vector<DownloadProfileChip> profile_chips_;            // the chips of the Profiles shown
  std::vector<std::pair<std::string, raw_ptr<LibraryFilterChip>>> profile_views_;
  raw_ptr<LibraryFilterChip> first_type_chip_ = nullptr;
  std::unique_ptr<LibraryKeyboardWatch> keyboard_;  // Keys and clicks anywhere in the page: the rings of the filter panel's controls
  bool queued_ = false;
  base::OneShotTimer refresh_, expiry_;
  base::RepeatingTimer coverage_;
  base::WeakPtrFactory<DownloadsView> weak_{this};
};
BEGIN_METADATA(DownloadsView)
END_METADATA

bool IncreasedContrast() {
  const auto* native = ui::NativeTheme::GetInstanceForNativeUi();
  return native && native->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore;
}
// The running downloads' count on a download button: a pill `height` tall
// ending at `corner`, its top right (its top left `from_left`), ringed in the
// colour behind it.
void PaintDownloadBadge(gfx::Canvas* canvas, const std::u16string& text, const ThemeTokens& tokens,
                        const gfx::Point& corner, bool from_left, SkColor behind, int height) {
  const DownloadBadgeColors colors = DownloadBadge(tokens, IncreasedContrast());
  const gfx::FontList font = gfx::FontList().DeriveWithSizeDelta(height - 4 - gfx::FontList().GetFontSize())
                                 .DeriveWithWeight(gfx::Font::Weight::BOLD);
  const int width = std::max(height, gfx::GetStringWidth(text, font) + height / 2);
  const gfx::Rect pill(from_left ? corner.x() : corner.x() - width, corner.y(), width, height);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  gfx::RectF ring(pill);
  ring.Outset(1.5f);
  flags.setColor(behind);
  canvas->DrawRoundRect(ring, ring.height() / 2, flags);
  flags.setColor(colors.fill);
  canvas->DrawRoundRect(gfx::RectF(pill), height / 2.f, flags);
  canvas->DrawStringRectWithFlags(text, font, colors.text, pill,
                                  gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

// The ring of a download button (DownloadRing) round `center`, `diameter`
// across, on `behind`: a track in the button's ink, and on it in the theme's
// accent as much as is filled, from the top clockwise. With nothing known it is
// an arc that has turned to `turn` (0 to 1).
void PaintDownloadRing(gfx::Canvas* canvas, const DownloadRing& ring, double filled, double turn, const gfx::PointF& center,
                       float diameter, PrismColor behind, SkColor ink, const ThemeTokens& tokens) {
  const DownloadRingColors colors = DownloadRingLook(tokens, behind, ink, IncreasedContrast());
  constexpr float kStroke = 2.25f;
  const float radius = (diameter - kStroke) / 2;
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(kStroke);
  flags.setColor(colors.track);
  canvas->DrawCircle(center, radius, flags);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  // A paused one is drawn in the ink: it does not move.
  flags.setColor(ring.state == DownloadRing::State::kPaused ? SkColorSetA(ink, 0x99) : SkColor(colors.fill));
  if (ring.filled && filled >= 0.999) {
    canvas->DrawCircle(center, radius, flags);
    return;
  }
  // Its start shows even before the first bytes.
  const double from = ring.filled ? 0 : turn;
  const double much = ring.filled ? (ring.state == DownloadRing::State::kPaused ? filled : std::max(filled, 0.02)) : 0.25;
  if (much <= 0) return;
  SkPathBuilder arc;
  arc.addArc(SkRect::MakeLTRB(center.x() - radius, center.y() - radius, center.x() + radius, center.y() + radius),
             static_cast<float>(from * 360 - 90), static_cast<float>(much * 360));
  canvas->DrawPath(arc.detach(), flags);
}

// The mark on a download button while a download waits for a choice: an
// exclamation mark in a circle `diameter` across, ringed in the colour behind.
void PaintDownloadWarning(gfx::Canvas* canvas, PrismColor behind, const gfx::PointF& center, float diameter) {
  const DownloadBadgeColors colors = DownloadWarningMark(behind, IncreasedContrast());
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(behind);
  canvas->DrawCircle(center, diameter / 2 + 1.5f, flags);
  flags.setColor(colors.fill);
  canvas->DrawCircle(center, diameter / 2, flags);
  flags.setColor(colors.text);
  const float stroke = diameter / 6;
  canvas->DrawRoundRect(gfx::RectF(center.x() - stroke / 2, center.y() - diameter * 0.3f, stroke, diameter * 0.36f),
                        stroke / 2, flags);
  canvas->DrawCircle(gfx::PointF(center.x(), center.y() + diameter * 0.24f), stroke * 0.6f, flags);
}

// The browser window's key presses and mouse presses, seen before the views (or
// the page) under them take them.
class ListWindowEvents : public ui::EventObserver {
 public:
  explicit ListWindowEvents(base::RepeatingCallback<void(const ui::Event&)> seen) : seen_(std::move(seen)) {}
  void OnEvent(const ui::Event& event) override { seen_.Run(event); }

 private:
  base::RepeatingCallback<void(const ui::Event&)> seen_;
};

// The sidebar Library button's downloads, as in Arc and Dia: not a bubble but a
// panel inside the sidebar, over its lowest rows, the sidebar's full width and
// standing on its footer (crescent/download_indicator_policy.h
// SidebarListBounds). It paints the sidebar's own backdrop, lined up with the
// sidebar's, and its top fades from clear to that backdrop, so it blends into
// the rows above; the rows show through the fade, and take the clicks there.
// It is left (`left`) on Escape, a press elsewhere in the window (the button's
// own press is the button's), when the window stops being the active one,
// when the window shows another Space, and when the sidebar collapses, narrows
// or hides its footer. The button closes it (Dismiss): hidden at once, removed
// after the task that closed it.
class SidebarDownloadsPanel : public views::View, public views::ViewTargeterDelegate,
                              public views::ViewObserver, public views::WidgetObserver,
                              public TabStripModelObserver {
  METADATA_HEADER(SidebarDownloadsPanel, views::View)
 public:
  SidebarDownloadsPanel(BrowserWindowInterface* browser, views::View* footer, views::View* button,
                        std::unique_ptr<views::View> tip,
                        std::unique_ptr<DownloadsView> list, base::RepeatingClosure left,
                        base::RepeatingClosure schedule_close)
      : window_(browser->GetWeakPtr()), space_(ActiveSpace(browser)), footer_(footer),
        footer_area_(footer->parent()), button_(button), left_(std::move(left)),
        schedule_close_(std::move(schedule_close)),
        events_(base::BindRepeating(&SidebarDownloadsPanel::WindowEvent, base::Unretained(this))) {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    // Over the empty part of the sidebar, which drags the window: a press here is the list's
    // (VerticalTabStripRegionView::IsPositionInWindowCaption).
    SetID(kDownloadsPanelViewId);
    SetNotifyEnterExitOnChild(true);
    // The tab list paints on its own layer; the panel must lie above it. Not
    // opaque: its top fades.
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    SetEventTargeter(std::make_unique<views::ViewTargeter>(this));
    GetViewAccessibility().SetRole(ax::mojom::Role::kDialog);
    GetViewAccessibility().SetName(std::u16string(u"Recent Downloads"));
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(kSidebarListFade - 6, 4, 0, 4)));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    if (tip) list->SetFooterTip(std::move(tip));
    list_ = AddChildView(std::move(list));
    layout->SetFlexForView(list_, 1);
  }
  ~SidebarDownloadsPanel() override { StopWatching(); }

  DownloadsView* list() { return list_; }
  bool dismissed() const { return dismissed_; }
  // Hidden now, removed from the sidebar once the task that closed it is done
  // (it may be one of the list's own buttons, or a layout of the sidebar).
  void Dismiss() {
    if (dismissed_) return;
    dismissed_ = true;
    StopWatching();
    SetVisible(false);
    RemoveSoon();
  }
  // Its button is going (and the sidebar may be): removed after this task.
  void DismissLater() {
    if (dismissed_) return;
    dismissed_ = true;
    RemoveSoon();
  }
  // The keyboard comes into the list, unless it is there: its newest row waiting
  // for a choice, else its newest.
  void TakeFocus() {
    views::FocusManager* focus = GetFocusManager();
    if (!focus || Contains(focus->GetFocusedView())) return;
    if (views::View* row = list_->RowToFocus()) row->RequestFocus();
  }

  // views::View:
  void AddedToWidget() override {
    views::View::AddedToWidget();
    if (dismissed_) return;
    card_ = parent() ? parent()->GetViewByID(kNowPlayingDockViewId) : nullptr;
    for (views::View* watched : {parent(), footer_area_.get(), footer_.get(), button_.get(), card_.get()}) {
      if (watched && !watched_.IsObservingSource(watched)) watched_.AddObservation(watched);
    }
    if (views::Widget* widget = GetWidget()) {
      if (!widget_.IsObservingSource(widget)) widget_.Observe(widget);
      if (!monitor_ && widget->GetNativeWindow()) {
        monitor_ = views::EventMonitor::CreateWindowMonitor(
            &events_, widget->GetNativeWindow(), {ui::EventType::kKeyPressed, ui::EventType::kMousePressed});
      }
    }
    if (window_ && !tabs_observed_) {
      window_->GetTabStripModel()->AddObserver(this);
      tabs_observed_ = true;
    }
    Place();
  }
  void RemovedFromWidget() override {
    StopWatching();
    views::View::RemovedFromWidget();
  }
  // The list grew or shrank (rows came or went, a warning opened).
  void ChildPreferredSizeChanged(views::View*) override { Place(); }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    if (!window_ || !parent() || width() <= 0 || height() <= 0) return;
    Profile* profile = window_->GetProfile();
    const ThemeTokens tokens = CurrentThemeTokens(profile);
    const AppearanceMode mode = ReadThemeSettings(profile->GetOriginalProfile()->GetPrefs()).prism_mode;
    const gfx::Size sidebar = parent()->size();
    if (backdrop_.isNull() || !(backdrop_tokens_ == tokens) || backdrop_mode_ != mode ||
        backdrop_sidebar_ != sidebar || backdrop_bounds_ != bounds()) {
      // The sidebar's backdrop where the panel lies on it (as Create a Space
      // paints it), then its top kSidebarListFade made to go from clear to
      // opaque (destination-in a gradient), so the rows above show through and
      // fade under it.
      gfx::Canvas layer(size(), 1.f, /*is_opaque=*/false);
      layer.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
      {
        gfx::ScopedCanvas lined_up(&layer);
        layer.Translate(gfx::Vector2d(-x(), -y()));
        cc::PaintFlags under;
        under.setColor(SkColor(tokens.sidebar_top) | 0xFF000000u);
        layer.DrawRect(gfx::RectF(gfx::SizeF(sidebar)), under);
        PaintSidebarBackdrop(&layer, gfx::RectF(gfx::SizeF(sidebar)), tokens, mode);
      }
      const float fade = std::min<float>(kSidebarListFade, height());
      const SkPoint points[2] = {{0, 0}, {0, fade}};
      const SkColor4f colors[2] = {SkColor4f::FromColor(SK_ColorTRANSPARENT), SkColor4f::FromColor(SK_ColorBLACK)};
      const SkScalar stops[2] = {0, 1};
      cc::PaintFlags mask;
      mask.setBlendMode(SkBlendMode::kDstIn);
      mask.setShader(cc::PaintShader::MakeLinearGradient(points, colors, stops, 2, SkTileMode::kClamp));
      layer.DrawRect(gfx::RectF(0, 0, width(), fade), mask);
      backdrop_ = gfx::ImageSkia::CreateFrom1xBitmap(layer.GetBitmap());
      backdrop_tokens_ = tokens;
      backdrop_mode_ = mode;
      backdrop_sidebar_ = sidebar;
      backdrop_bounds_ = bounds();
    }
    canvas->DrawImageInt(backdrop_, 0, 0);
  }
  // Nothing beneath the panel is clickable through it, but for its fade.
  bool OnMousePressed(const ui::MouseEvent&) override { return true; }
  void OnMouseExited(const ui::MouseEvent&) override {
    if (!dismissed_) schedule_close_.Run();
  }

  // views::ViewTargeterDelegate: the upper half of the fade is the rows'.
  bool DoesIntersectRect(const views::View* target, const gfx::Rect& rect) const override {
    return rect.CenterPoint().y() >= kSidebarListFade / 2 &&
           views::ViewTargeterDelegate::DoesIntersectRect(target, rect);
  }

  // views::ViewObserver: the sidebar, the footer's area, the footer or the
  // button moved, resized, hid or went.
  void OnViewBoundsChanged(views::View* observed) override {
    if (observed == button_) return;
    Place();
  }
  void OnViewVisibilityChanged(views::View* observed, views::View* starting, bool visible) override {
    if (observed == card_ && starting == card_) {  // Something began to play, or ended.
      Place();
      return;
    }
    if (!visible) LeaveSoon();
  }
  void OnViewIsDeleting(views::View* observed) override {
    watched_.RemoveObservation(observed);
    if (observed == footer_) footer_ = nullptr;
    if (observed == footer_area_) footer_area_ = nullptr;
    if (observed == button_) button_ = nullptr;
    if (observed == card_) card_ = nullptr;
    if (observed != parent()) LeaveSoon();
  }

  // views::WidgetObserver: another window (or a sheet of this one) took the front.
  void OnWidgetActivationChanged(views::Widget*, bool active) override {
    if (!active) LeaveSoon();
  }
  void OnWidgetDestroying(views::Widget*) override { StopWatching(); }

  // TabStripModelObserver: the window shows another Space.
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange&,
                              const TabStripSelectionChange& selection) override {
    if (window_ && selection.active_tab_changed() && ActiveSpace(window_.get()) != space_) LeaveSoon();
  }
  void OnTabStripModelDestroyed(TabStripModel*) override { tabs_observed_ = false; }

 private:
  // Standing on the footer, the sidebar's full width, as tall as the list up to
  // its share of the sidebar; left once the sidebar can't have it.
  void Place() {
    views::View* sidebar = parent();
    if (dismissed_ || !sidebar || !footer_ || !window_) return;
    auto* strip = tabs::VerticalTabStripStateController::From(window_.get());
    if (!footer_->IsDrawn() || !SidebarListFits(sidebar->width(), strip && strip->IsCollapsed())) {
      LeaveSoon();
      return;
    }
    const int footer_top = views::View::ConvertPointToTarget(footer_, sidebar, gfx::Point()).y();
    // While something is looked for the list stays as tall as it was, and the
    // search field under the pointer where it is.
    int wanted = std::max(GetHeightForWidth(sidebar->width()), list_->Narrowed() ? height() : 0);
    if (card_ && card_->GetVisible())
      wanted = SidebarListOverCard(wanted, footer_top, views::View::ConvertPointToTarget(card_, sidebar, gfx::Point()).y());
    const gfx::Rect place = SidebarListBounds(sidebar->size(), footer_top, wanted);
    if (place != bounds()) SetBoundsRect(place);
    // The backdrop is lined up with the sidebar's, which may have resized.
    SchedulePaint();
  }
  void WindowEvent(const ui::Event& event) {
    if (dismissed_ || !GetVisible()) return;
    // A row's menu (or the button's) takes its own keys and presses.
    if (download_menu_depth || views::MenuController::GetActiveInstance()) return;
    if (event.type() == ui::EventType::kKeyPressed) {
      if (event.AsKeyEvent()->key_code() == ui::VKEY_ESCAPE && !list_->TakesEscape()) LeaveSoon();
      return;
    }
    if (event.type() != ui::EventType::kMousePressed || !event.IsLocatedEvent()) return;
    // Aura's event observer reports the root location in screen coordinates,
    // even when the click lands in a child window such as web contents.
    gfx::Point screen_location = event.AsLocatedEvent()->root_location();
#if BUILDFLAG(IS_MAC)
    // The macOS monitor reports coordinates relative to the window's content.
    views::View::ConvertPointToScreen(GetWidget()->GetRootView(),
                                      &screen_location);
#endif
    gfx::Point in_panel = screen_location;
    views::View::ConvertPointFromScreen(this, &in_panel);
    if (HitTestPoint(in_panel)) return;
    if (button_) {
      gfx::Point on_button = screen_location;
      views::View::ConvertPointFromScreen(button_, &on_button);
      if (button_->HitTestPoint(on_button)) return;
    }
    LeaveSoon();
  }
  // After the event, layout or notification that asked: the button closes the
  // list (or, with the button gone, the panel removes itself).
  void LeaveSoon() {
    if (dismissed_ || leaving_) return;
    leaving_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<SidebarDownloadsPanel> panel) {
                         // Closed meanwhile: the button may show a newer list.
                         if (!panel || panel->dismissed_) return;
                         panel->leaving_ = false;
                         if (panel->left_) panel->left_.Run();
                         if (panel && !panel->dismissed_) panel->Dismiss();
                       },
                       weak_.GetWeakPtr()));
  }
  void RemoveSoon() {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<SidebarDownloadsPanel> panel) {
                         if (panel && panel->parent()) panel->parent()->RemoveChildViewT(panel.get());
                       },
                       weak_.GetWeakPtr()));
  }
  void StopWatching() {
    monitor_.reset();
    watched_.RemoveAllObservations();
    widget_.Reset();
    if (tabs_observed_ && window_) window_->GetTabStripModel()->RemoveObserver(this);
    tabs_observed_ = false;
  }

  Window window_;
  const std::string space_;  // The Space the window showed when the list opened.
  raw_ptr<views::View> footer_;
  raw_ptr<views::View> footer_area_;  // The footer's parent: it moves with it.
  raw_ptr<views::View> button_;
  raw_ptr<views::View> card_ = nullptr;  // The Now Playing card's place, on the footer.
  base::RepeatingClosure left_;
  base::RepeatingClosure schedule_close_;
  raw_ptr<DownloadsView> list_ = nullptr;
  bool dismissed_ = false;
  bool leaving_ = false;
  bool tabs_observed_ = false;
  ListWindowEvents events_;
  std::unique_ptr<views::EventMonitor> monitor_;
  base::ScopedMultiSourceObservation<views::View, views::ViewObserver> watched_{this};
  base::ScopedObservation<views::Widget, views::WidgetObserver> widget_{this};
  gfx::ImageSkia backdrop_;
  ThemeTokens backdrop_tokens_;
  AppearanceMode backdrop_mode_{};
  gfx::Size backdrop_sidebar_;
  gfx::Rect backdrop_bounds_;
  base::WeakPtrFactory<SidebarDownloadsPanel> weak_{this};
};
BEGIN_METADATA(SidebarDownloadsPanel)
END_METADATA

// The sidebar footer's button (the Library), tabs on top's Downloads button (in
// the tab strip) and the hidden sidebar's corner: all show the recent downloads
// on hover and count the downloads running. While one runs, and after it until
// the list was looked at, the button is a download arrow in a ring that fills
// (DownloadRing), and a press opens the list instead of the Library. A private
// window keeps no Library, so there the footer's button is a Downloads button
// too. The footer's button shows the list inside the sidebar
// (SidebarDownloadsPanel), unless the sidebar is too narrow for it; the others
// show it in a bubble.
class LibraryButton : public views::ImageButton, public views::ContextMenuController,
                      public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(LibraryButton, views::ImageButton)
 public:
  enum class Place { kSidebar, kTabStrip, kCorner };
  LibraryButton(BrowserWindowInterface* browser, Place place)
      : views::ImageButton(base::BindRepeating(&LibraryButton::Open, base::Unretained(this))),
        window_(browser->GetWeakPtr()), place_(place),
        library_(place == Place::kSidebar && !browser->GetProfile()->IsOffTheRecord()) {
    SetTooltipText(Name() + u" — hover for recent downloads");
    GetViewAccessibility().SetName(Name());
    SetPreferredSize(place == Place::kTabStrip ? gfx::Size(28, 28)
                     : place == Place::kCorner ? gfx::Size(kDownloadCornerWidth, kDownloadCornerHeight)
                                               : gfx::Size(32,32));
    if (place != Place::kCorner) {
      // The corner paints itself.
      views::ConfigureVectorImageButton(this);
      views::SetImageFromVectorIconWithColor(this, library_ ? kLibraryIcon : vector_icons::kDownloadIcon,
          views::IconColors(kColorToolbarButtonIcon, kColorToolbarButtonIconDisabled),
          place == Place::kTabStrip ? std::optional<int>(16)
                                    : library_ ? std::nullopt : std::optional<int>(18));
    }
    SetEnabled(browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL);
    // The list is reached from the keyboard and a screen reader too: the down
    // arrow, or the button's menu ("show menu"), opens it.
    SetFocusBehavior(FocusBehavior::ALWAYS);
    set_context_menu_controller(this);
    // The recent downloads list is this button's bubble: its title names the
    // button and its key, and no system tooltip covers it. Where no list shows
    // (the Library before it can open), the plain bubble names the button
    // (crescent/shortcut_tooltip.h).
    SetShortcutTooltip(this, base::BindRepeating(
        [](base::WeakPtr<LibraryButton> button) -> std::optional<ShortcutTip> {
          if (!button || !button->window_) return std::nullopt;
          BrowserWindowInterface* window = button->window_.get();
          const bool lists = !button->library_ || CanUseArchive(window) || button->ForDownloads();
          return ShortcutTip{.name = lists ? u"" : u"Library",
                             .shortcut = CurrentShortcut(window, button->Command()),
                             .help = button->Waiting() ? u"A download needs your choice"
                                     : lists           ? u"Hover for recent downloads"
                                                       : u""};
        }, weak_.GetWeakPtr()));
  }
  // Whether a download of this window's Profile waits for a choice.
  bool Waiting() const { return count_ && count_->waiting() > 0; }
  // What the ring around the download arrow shows.
  DownloadRing Ring() const { return count_ ? count_->ring() : DownloadRing(); }
  // Whether the button stands for the downloads now, whatever it opens otherwise.
  bool ForDownloads() const { return Ring().shown() || Waiting(); }
  bool ListPinned() const { return pinned_ && ListOpen(); }
  bool ListOpen() const { return (widget_ && !widget_->IsClosed()) || OpenPanel(); }
  // Opens the recent downloads list on the keyboard, to stay until left: at its
  // newest row (one that waits for a choice first), or with `search` in its
  // search field.
  void ShowList(bool search = false) {
    ShowDownloads();
    if (!ListOpen()) return;
    if (search && !Waiting() && List()) {
      if (widget_ && !widget_->IsClosed()) widget_->Activate();
      List()->FocusSearch();
      Pin();
      return;
    }
    Pin();
    if (auto* list = List()) {
      if (views::View* row = list->RowToFocus()) row->RequestFocus();
    }
  }
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    if (event.key_code() == ui::VKEY_DOWN && !event.IsCommandDown() && !event.IsControlDown() && !event.IsAltDown()) {
      ShowList();
      return true;
    }
    return views::ImageButton::OnKeyPressed(event);
  }
  void ShowContextMenuForViewImpl(views::View* source, const gfx::Point& point,
                                  ui::mojom::MenuSourceType source_type) override {
    Close();
    menu_.Clear();
    menu_.AddItem(kRecentList, u"Recent Downloads");
    menu_.AddItem(kAllDownloads, u"All Downloads");
    menu_runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::CONTEXT_MENU);
    menu_runner_->RunMenuAt(GetWidget(), nullptr, gfx::Rect(point, gfx::Size()), views::MenuAnchorPosition::kTopLeft,
                            source_type);
  }
  void ExecuteCommand(int command, int) override {
    // After the menu is gone.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<LibraryButton> button, int command) {
          if (!button) return;
          if (command == kRecentList) button->ShowList();
          else ShowAllDownloads(button->window_);
        }, weak_.GetWeakPtr(), command));
  }
  ~LibraryButton() override {
    weak_.InvalidateWeakPtrs();
    turning_.Stop();
    // The sidebar may be going too, so nothing of it is touched now: the panel
    // goes after this task, if it is still there.
    if (auto* panel = OpenPanel()) panel->DismissLater();
    widget_.reset(); bubble_.reset();
  }
  void AddedToWidget() override {
    views::ImageButton::AddedToWidget();
    if (!count_ && window_ && window_->GetType() == BrowserWindowInterface::TYPE_NORMAL) {
      count_ = std::make_unique<DownloadCount>(window_->GetProfile(),
          base::BindRepeating(&LibraryButton::CountChanged, base::Unretained(this)));
      CountChanged();
    }
  }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    const DownloadRing ring = Ring();
    if (!window_ || place_ == Place::kCorner || !ForDownloads()) views::ImageButton::PaintButtonContents(canvas);
    if (!window_) return;
    const int count = count_ ? count_->count() : 0;
    const std::u16string badge =
        ShowsDownloadCount(count, ring.shown() && place_ != Place::kCorner) ? DownloadBadgeText(count) : std::u16string();
    const ThemeTokens tokens = CurrentThemeTokens(window_->GetProfile());
    // The button's canvas mirrors in a right-to-left window, which would turn
    // the count around: drawn unmirrored, at the mirrored places.
    gfx::ScopedCanvas unmirrored(canvas);
    unmirrored.FlipIfRTL(width());
    if (place_ == Place::kCorner) {
      PaintCorner(canvas, badge, tokens);
      return;
    }
    const bool strip = place_ == Place::kTabStrip;
    const PrismColor behind = (strip ? tokens.frame : tokens.sidebar_bottom) | 0xFF000000u;
    if (ForDownloads()) {
      const SkColor ink = GetColorProvider()->GetColor(kColorToolbarButtonIcon);
      const gfx::PointF center(width() / 2.f, height() / 2.f);
      if (ring.shown()) PaintDownloadRing(canvas, ring, RingFilled(), RingTurn(), center, strip ? 24 : 26, behind, ink, tokens);
      gfx::ScopedCanvas scoped(canvas);
      const int size = strip ? 18 : 20;
      canvas->Translate(gfx::Vector2d((width() - size) / 2, (height() - size) / 2));
      gfx::PaintVectorIcon(canvas, kDownloadArrowIcon, size, ink);
    }
    if (!badge.empty()) {
      // The tab strip's button is smaller: its badge keeps to the corner.
      PaintBadgeAt(canvas, badge, tokens, strip ? gfx::Point(width(), 0) : gfx::Point(width() - 1, 1), behind,
                   strip ? 12 : 14);
    }
    if (Waiting()) {
      const float diameter = strip ? 11 : 12;
      // At the bottom of the side away from the count, so both leave the
      // button's picture in view.
      PaintDownloadWarning(canvas, behind, Mirrored(gfx::PointF(diameter / 2 + 1.5f, height() - diameter / 2 - 1.5f)),
                           diameter);
    }
  }
  void VisibilityChanged(views::View* starting_from, bool is_visible) override {
    views::ImageButton::VisibilityChanged(starting_from, is_visible);
    if (!IsDrawn()) Close();
  }
  // gfx::AnimationDelegate: the ring on its way to a new amount.
  void AnimationProgressed(const gfx::Animation* animation) override {
    if (animation == &ring_step_) SchedulePaint();
    else views::ImageButton::AnimationProgressed(animation);
  }
  void AnimationEnded(const gfx::Animation* animation) override {
    if (animation == &ring_step_) SchedulePaint();
    else views::ImageButton::AnimationEnded(animation);
  }
  void OnMouseEntered(const ui::MouseEvent& event) override {
    views::ImageButton::OnMouseEntered(event); close_.Stop();
    hover_.Start(FROM_HERE, kDownloadListOpens,
        base::BindOnce(&LibraryButton::ShowDownloads, weak_.GetWeakPtr()));
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    views::ImageButton::OnMouseExited(event); hover_.Stop(); ScheduleClose();
  }
 private:
  // The corner's own surface over the page: the download arrow and the count.
  void PaintCorner(gfx::Canvas* canvas, const std::u16string& badge, const ThemeTokens& tokens) {
    const PrismColor ink = tokens.panel_text | 0xFF000000u;
    PrismColor surface = OpaqueOver(tokens.sidebar_bottom | 0xFF000000u, tokens.panel);
    if (GetState() == STATE_HOVERED || GetState() == STATE_PRESSED) surface = themecolor::Mix(surface, ink, 0.1);
    gfx::RectF chip(GetLocalBounds());
    chip.Inset(0.5f);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(surface);
    canvas->DrawRoundRect(chip, 10, flags);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1);
    flags.setColor(IncreasedContrast() ? ink : tokens.panel_line);
    canvas->DrawRoundRect(chip, 10, flags);
    {
      const gfx::PointF center = Mirrored(gfx::PointF(18, height() / 2.f));
      if (const DownloadRing ring = Ring(); ring.shown())
        PaintDownloadRing(canvas, ring, RingFilled(), RingTurn(), center, 23, surface, ink, tokens);
      gfx::ScopedCanvas scoped(canvas);
      canvas->Translate(gfx::Vector2d(static_cast<int>(center.x()) - 9, (height() - 18) / 2));
      gfx::PaintVectorIcon(canvas, kDownloadArrowIcon, 18, ink);
    }
    if (!badge.empty())
      PaintBadgeAt(canvas, badge, tokens, gfx::Point(width() - 8, (height() - 14) / 2), surface, 14);
    // On the arrow, or where the count would be while none runs.
    if (Waiting()) {
      PaintDownloadWarning(canvas, surface,
                           Mirrored(badge.empty() ? gfx::PointF(width() - 16, height() / 2.f)
                                                  : gfx::PointF(27, height() - 8)),
                           badge.empty() ? 14 : 11);
    }
  }
  // A place given for a left-to-right button, where this window puts it.
  gfx::PointF Mirrored(gfx::PointF point) const {
    if (base::i18n::IsRTL()) point.set_x(width() - point.x());
    return point;
  }
  void PaintBadgeAt(gfx::Canvas* canvas, const std::u16string& badge, const ThemeTokens& tokens, gfx::Point top_right,
                    SkColor behind, int height) const {
    const bool mirrored = base::i18n::IsRTL();
    if (mirrored) top_right.set_x(width() - top_right.x());
    PaintDownloadBadge(canvas, badge, tokens, top_right, /*from_left=*/mirrored, behind, height);
  }
  std::u16string Name() const { return library_ ? u"Library" : u"Downloads"; }
  // The command that opens what the button opens.
  int Command() const { return library_ ? kViewArchiveCommand : IDC_SHOW_DOWNLOADS; }
  void CountChanged() {
    const DownloadRing ring = Ring();
    GetViewAccessibility().SetName(DownloadButtonName(ForDownloads() ? u"Downloads" : Name(), count_ ? count_->count() : 0,
                                                      count_ ? count_->waiting() : 0,
                                                      ring.state == DownloadRing::State::kFinished));
    FollowRing(ring);
    SchedulePaint();
  }
  // The ring fills towards the new amount, from where it is; a new download, less
  // motion and an unknown length begin afresh. Without a length it turns.
  void FollowRing(const DownloadRing& ring) {
    const double to = ring.filled.value_or(0.0);
    const bool moves = gfx::Animation::ShouldRenderRichAnimation() && !gfx::Animation::PrefersReducedMotion();
    if (to != ring_to_) {
      const double shown = RingFilled();
      ring_from_ = moves && to > shown ? shown : to;
      ring_to_ = to;
      ring_step_.Stop();
      if (ring_from_ != to) ring_step_.Start();
    }
    if (ring.state == DownloadRing::State::kRunning && !ring.filled && moves) {
      if (!turning_.IsRunning()) {
        turning_since_ = base::TimeTicks::Now();
        turning_.Start(FROM_HERE, base::Milliseconds(33), base::BindRepeating(&LibraryButton::SchedulePaint, base::Unretained(this)));
      }
    } else {
      turning_.Stop();
    }
  }
  double RingFilled() const {
    return ring_step_.is_animating() ? ring_step_.CurrentValueBetween(ring_from_, ring_to_) : ring_to_;
  }
  double RingTurn() const {
    if (!turning_.IsRunning()) return 0;
    constexpr base::TimeDelta kTurn = base::Milliseconds(1400);
    return ((base::TimeTicks::Now() - turning_since_) % kTurn) / kTurn;
  }
  void Open() {
    // While the button stands for the downloads (one runs, has finished unseen
    // or waits for a choice), it opens their list and keeps it open; pressed
    // again, all of them. A press on the button closes the open list (it loses
    // the keyboard) before it gets here.
    const bool leaving = ListPinned() || base::TimeTicks::Now() - left_list_ < base::Milliseconds(500);
    if (ForDownloads() && !leaving) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
          base::BindOnce(&LibraryButton::ShowList, weak_.GetWeakPtr(), /*search=*/true));
      return;
    }
    // Leaving a list is a look at it, which ends what the button stood for.
    const bool downloads = ForDownloads() || leaving;
    Close();
    Seen();
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](Window window, bool library, bool downloads) {
          if (!window) return;
          // Without a Library (tabs on top, a private window) the full list is
          // the Downloads page.
          if (downloads) ShowAllDownloads(window);
          else if (library) ShowLibrary(window.get());
          else chrome::ShowDownloads(window.get());
        }, window_, library_, downloads));
  }
  // The downloads were looked at: a finished one is no news any more.
  void Seen() { if (window_) MarkDownloadsSeen(window_->GetProfile()); }
  void ShowDownloads() {
    if (!window_ || !GetVisible() || (library_ && !CanUseArchive(window_.get()) && !ForDownloads()) || !GetWidget()) return;
    if (ListOpen()) return;
    if (ShowInSidebar()) return;
    widget_.reset(); bubble_.reset();
    pinned_ = false;
    const auto generation = ++generation_;
    const bool below = place_ == Place::kTabStrip;  // The list opens below the button, else above it.
    const bool right_corner = place_ == Place::kCorner && SidebarIsOnRight() && !base::i18n::IsRTL();
    bubble_ = std::make_unique<views::BubbleDialogDelegate>(
        this, below ? views::BubbleBorder::TOP_RIGHT
              : right_corner ? views::BubbleBorder::BOTTOM_RIGHT : views::BubbleBorder::BOTTOM_LEFT,
        views::BubbleBorder::DIALOG_SHADOW, /*autosize=*/true);
    bubble_->SetTitle(Name());
    bubble_->SetShowTitle(true);
    bubble_->SetButtons(0);
    bubble_->SetShowCloseButton(true);
    bubble_->SetContentsView(MakeList(/*in_sidebar=*/false));
    widget_ = views::BubbleDialogDelegate::CreateBubble(bubble_.get(), base::BindOnce(
        [](base::WeakPtr<LibraryButton> button, uint64_t generation, views::Widget::ClosedReason) {
          if (!button) return;
          if (button->pinned_) button->left_list_ = base::TimeTicks::Now();
          button->Seen();
          base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
              base::BindOnce(&LibraryButton::Cleanup, button, generation));
        }, weak_.GetWeakPtr(), generation));
    if (auto* frame = bubble_->GetBubbleFrameView()) frame->SetTitleView(MakeTitle(/*in_sidebar=*/false));
    widget_->ShowInactive();
  }
  // The footer's button shows the list inside the sidebar, where the sidebar
  // has room for it (crescent/download_indicator_policy.h SidebarListFits).
  bool ShowInSidebar() {
    if (place_ != Place::kSidebar || !parent()) return false;
    BrowserView* view = BrowserView::GetBrowserViewForBrowser(window_.get());
    views::View* sidebar = view ? view->crescent_sidebar() : nullptr;
    auto* strip = tabs::VerticalTabStripStateController::From(window_.get());
    if (!sidebar || !sidebar->Contains(this) || !SidebarListFits(sidebar->width(), strip && strip->IsCollapsed()))
      return false;
    widget_.reset(); bubble_.reset();
    pinned_ = false;
    auto* panel = sidebar->AddChildView(std::make_unique<SidebarDownloadsPanel>(
        window_.get(), /*footer=*/parent(), this, MakeTitle(/*in_sidebar=*/true),
        MakeList(/*in_sidebar=*/true),
        base::BindRepeating(&LibraryButton::LeaveList, weak_.GetWeakPtr()),
        base::BindRepeating(&LibraryButton::ScheduleClose, weak_.GetWeakPtr())));
    panel_.SetView(panel);
    GetViewAccessibility().SetIsExpanded();
    return true;
  }
  // The recent downloads list, for the bubble or the sidebar.
  std::unique_ptr<DownloadsView> MakeList(bool in_sidebar) {
    return std::make_unique<DownloadsView>(window_.get(), true,
        base::BindRepeating(&LibraryButton::CancelClose, weak_.GetWeakPtr()),
        base::BindRepeating(&LibraryButton::ScheduleClose, weak_.GetWeakPtr()), /*media=*/false, in_sidebar,
        base::BindRepeating(&LibraryButton::Pin, weak_.GetWeakPtr()),
        base::BindRepeating(&LibraryButton::Close, weak_.GetWeakPtr()));
  }
  // The button's name and its keycaps: the bubble's title row, and at the end of
  // the last line of the sidebar's list, where it reads as the sidebar's own
  // words do.
  std::unique_ptr<views::View> MakeTitle(bool in_sidebar) {
    auto title = std::make_unique<views::View>();
    title->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
        gfx::Insets(), 8))->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    auto* name = title->AddChildView(std::make_unique<views::Label>(
        Name(), in_sidebar ? views::style::CONTEXT_LABEL : views::style::CONTEXT_DIALOG_TITLE));
    name->SetSubpixelRenderingEnabled(false);
    if (in_sidebar) {
      name->SetEnabledColor(kColorToolbarButtonIcon);
      title->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 8)));
    }
    if (auto keys = CreateShortcutKeycaps(CurrentShortcut(window_.get(), Command())))
      title->AddChildView(std::move(keys));
    return title;
  }
  // The list in the sidebar, while it shows.
  SidebarDownloadsPanel* OpenPanel() const {
    // The tracker hands out a const view from a const method; the panel is this button's to change.
    auto* panel = const_cast<SidebarDownloadsPanel*>(views::AsViewClass<SidebarDownloadsPanel>(panel_.view()));
    return panel && !panel->dismissed() ? panel : nullptr;
  }
  // The open list's rows.
  DownloadsView* List() {
    if (auto* panel = OpenPanel()) return panel->list();
    if (!bubble_ || !widget_ || widget_->IsClosed()) return nullptr;
    return views::AsViewClass<DownloadsView>(bubble_->GetContentsView());
  }
  void CancelClose() { close_.Stop(); }
  // A warning opened in the list: it stays until the person leaves it (a click
  // elsewhere, Escape or the close button), and takes the keyboard.
  void Pin() {
    pinned_ = true;
    close_.Stop();
    if (widget_ && !widget_->IsClosed() && !widget_->IsActive()) widget_->Activate();
    if (auto* panel = OpenPanel()) {
      if (GetWidget() && !GetWidget()->IsActive()) GetWidget()->Activate();
      panel->TakeFocus();
    }
  }
  void ScheduleClose() {
    close_.Start(FROM_HERE, kDownloadListCloses,
        base::BindOnce(&LibraryButton::CloseIfOutside, weak_.GetWeakPtr()));
  }
  void CloseIfOutside() {
    if (pinned_) return;
    if (download_menu_depth || views::MenuController::GetActiveInstance()) { ScheduleClose(); return; }
    if (!IsMouseHovered() && !ListHovered()) Close();
  }
  bool ListHovered() const {
    if (auto* panel = OpenPanel()) return panel->IsMouseHovered();
    return widget_ && !widget_->IsClosed() && widget_->GetContentsView()->IsMouseHovered();
  }
  void Close() {
    hover_.Stop(); close_.Stop(); pinned_ = false;
    if (widget_ && !widget_->IsClosed()) widget_->Close();
    if (auto* panel = OpenPanel()) {
      // The keyboard was in the list: it comes back to the button.
      views::FocusManager* focus = GetFocusManager();
      if (focus && panel->Contains(focus->GetFocusedView()) && IsDrawn()) RequestFocus();
      panel->Dismiss();
      GetViewAccessibility().SetIsCollapsed();
      Seen();
    }
  }
  // The list in the sidebar was left (Escape, a press elsewhere, another window
  // or Space, a sidebar that can't have it), as a bubble is by losing the front.
  void LeaveList() {
    if (pinned_) left_list_ = base::TimeTicks::Now();
    Close();
  }
  void Cleanup(uint64_t generation) {
    if (generation != generation_) return;
    widget_.reset(); bubble_.reset();
    // The corner stayed for its list; it may go now.
    if (place_ == Place::kCorner && parent()) parent()->InvalidateLayout();
  }
  uint64_t generation_ = 0;
  Window window_;
  const Place place_;
  const bool library_;  // Opens the Library; otherwise the Downloads page.
  bool pinned_ = false;  // The list stays until left (a warning was opened).
  base::TimeTicks left_list_;  // When a pinned list was last left.
  std::unique_ptr<DownloadCount> count_;
  base::OneShotTimer hover_, close_;
  // The ring: from and to which amount it moves, and the turning of an unknown one.
  double ring_from_ = 0, ring_to_ = 0;
  gfx::LinearAnimation ring_step_{kDownloadRingStep, gfx::LinearAnimation::kDefaultFrameRate, this};
  base::RepeatingTimer turning_;
  base::TimeTicks turning_since_;
  ui::SimpleMenuModel menu_{this};
  std::unique_ptr<views::MenuRunner> menu_runner_;
  std::unique_ptr<views::BubbleDialogDelegate> bubble_;
  std::unique_ptr<views::Widget> widget_;
  views::ViewTracker panel_;  // The list in the sidebar (SidebarDownloadsPanel).
  base::WeakPtrFactory<LibraryButton> weak_{this};
};
BEGIN_METADATA(LibraryButton)
END_METADATA
}  // namespace

void CloseLibrary(BrowserWindowInterface* browser) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (view && view->crescent_sidebar()) view->crescent_sidebar()->SetCrescentLibrary(nullptr);
}
namespace {
class LibraryNavButton : public LibraryTextButton {
 METADATA_HEADER(LibraryNavButton,LibraryTextButton)
 public:
 LibraryNavButton(base::RepeatingClosure callback,const std::u16string& title,const gfx::VectorIcon& icon,bool selected)
  :LibraryTextButton(std::move(callback),u"",selected) {
  label()->SetVisible(false); image_container_view()->SetVisible(false);
  SetBorder(views::CreateEmptyBorder(gfx::Insets()));
  SetPreferredSize(gfx::Size(100,78));SetMinSize(gfx::Size(100,60));
  auto* box=SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,gfx::Insets::VH(10,4),6));
  box->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
  box->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  auto* glyph=AddChildView(std::make_unique<views::ImageView>());
  glyph->SetImage(ui::ImageModel::FromVectorIcon(icon,kColorToolbarButtonIcon,26));
  auto* label=AddChildView(std::make_unique<views::Label>(title));
  label->SetEnabledColor(kColorToolbarButtonIcon);label->SetSubpixelRenderingEnabled(false);
  label->SetFontList(label->font_list().DeriveWithWeight(gfx::Font::Weight::BOLD));
  GetViewAccessibility().SetName(title);
 }
};
BEGIN_METADATA(LibraryNavButton)
END_METADATA
// The Library's panel (rail and page).
class LibraryPanel : public views::View {
 METADATA_HEADER(LibraryPanel,views::View)
};
BEGIN_METADATA(LibraryPanel)
END_METADATA
// A Space's card on the Spaces page. A right-click on its header opens the Space's menu (Arc's: rename, Set Profile, Delete Space, ...), the one
// the "⋯" in the card's footer (SpaceCardHandle's neighbour) and a right-click on the Space's icon in the sidebar open. The card is painted with the look
// its Space has (SpaceThemeTokens: the Space's own look, or its Profile's theme), shown or not, previewed or saved.
// Top to bottom it is the Space's sidebar: the Favorites (CardFavorites; the Profile's, so every card of one Profile has the same), the Space's title (CardTitleRow), then its list: folders, open or
// shut as in the sidebar, and pins in one outline (SpaceOutline), then, when the Space has snoozed pins, its Snoozed section (SpaceSnoozedOutline), then the line with "↓ Clear" at its end, "New Tab" and
// the Space's Today tabs (SpaceTodayOutline), all in one scroll. What only the page has (the drag handle, the Profile, the theme, "⋯") is in the footer.
class SpaceCard : public views::View, public views::ContextMenuController {
 METADATA_HEADER(SpaceCard,views::View)
 public:
 SpaceCard(ThemeTokens tokens,std::string key):tokens_(tokens),key_(std::move(key)) { set_context_menu_controller(this); }
 void SetContextMenu(base::RepeatingCallback<void(views::View*,const gfx::Point&)> show) { show_=std::move(show); }
 void ShowContextMenuForViewImpl(views::View* source,const gfx::Point& point,ui::mojom::MenuSourceType) override { if(show_) show_.Run(source,point); }
 const ThemeTokens& tokens() const { return tokens_; }
 // The look the card is painted with changed (a preview, a save): the card and what is drawn in it follow, without the page being built again. Each part that holds colours says how
 // it takes the new ones (OnRestyle).
 void OnRestyle(base::RepeatingCallback<void(const ThemeTokens&)> restyle) { restyle_.push_back(std::move(restyle)); }
 base::OneShotTimer& label_colors_due() { return label_colors_due_; }
 void SetTokens(const ThemeTokens& tokens);  // defined after the row's class
 // The card is narrow (SpaceCardChipCompact): what shows in it that can be smaller is.
 void OnCompact(base::RepeatingCallback<void(bool)> compact) { compact_cbs_.push_back(std::move(compact)); }
 void SetCompact(bool compact) {
  if(compact_==compact) return;
  compact_=compact;
  for(const auto& cb:compact_cbs_) cb.Run(compact_);
 }
 // The card's name in the page's records ("<Profile>/<Space>"), and the key of one of its folders in the page's set of open ones.
 const std::string& key() const { return key_; }
 std::string FolderKey(const std::string& folder) const { return key_+"/"+folder; }
 void SetList(views::ScrollView* scroll,SidebarRowList* rows) {list_=scroll;rows_=rows;}
 views::ScrollView* list() const { return list_; }
 // The card's rows: a list that builds a view only for the rows that show (sidebar_row_list.h).
 SidebarRowList* row_list() const { return rows_; }
 void SetFavorites(CardFavorites* favorites) { favorites_=favorites; }
 CardFavorites* favorites() const { return favorites_; }
 // Shows or hides the rows of the Snoozed section as it is folded here (`folded`: SpaceCard::FolderKey of the folded ones).
 void ApplyOpen(const std::set<std::string>& folded) {
  if(rows_) rows_->SetOpenFolders(OpenIds(rows_->rows(),folded));
 }
 // The Space's rows now (SpaceOutline): what differs from what shows is moved, added or repainted in place. Returns what changed.
 OutlineDiff SetRows(std::vector<SpaceOutlineRow> rows,const std::set<std::string>& folded) {
  if(!rows_) return {};
  const auto ids=OpenIds(rows,folded);
  return rows_->SetRows(std::move(rows),ids);
 }
 std::set<std::string> OpenIds(const std::vector<SpaceOutlineRow>& rows,const std::set<std::string>& folded) const {
  std::set<std::string> ids;
  for(const auto& row:rows) {
   // A folder is open or shut as in the sidebar.
   if(row.kind==SpaceOutlineRow::Kind::kFolder && !row.collapsed) ids.insert(row.id);
   // The Snoozed section starts open, as the sidebar's does: its key in the set means it was folded here (spaces_snoozed_policy.h).
   if(row.kind==SpaceOutlineRow::Kind::kSnoozeHeader && SnoozedSectionOpen(folded.contains(FolderKey(row.id)))) ids.insert(row.id);
  }
  return ids;
 }
 // Whether the Space's Profile shows Prism in colour or mono (Prism's facets are painted in it).
 void SetMode(AppearanceMode mode) {
  if(mode_==mode) return;
  mode_=mode;
  SchedulePaint();
 }
 void OnPaintBackground(gfx::Canvas* canvas) override {
  // The Space's sidebar as it paints: its fill and glow, facets, texture and grain (PaintSidebarBackdrop), drawn once for a look and a size and
  // kept, as a row repaints the card under it. The card's layer rounds its corners.
  const float scale=canvas->image_scale();
  if(backdrop_.isNull() || !(backdrop_tokens_==tokens_) || backdrop_mode_!=mode_ || backdrop_size_!=size() || backdrop_scale_!=scale) {
   gfx::Canvas layer(size(),scale,/*is_opaque=*/false);
   layer.DrawColor(SK_ColorTRANSPARENT,SkBlendMode::kSrc);
   PaintSidebarBackdrop(&layer,gfx::RectF(gfx::SizeF(size())),tokens_,mode_);
   backdrop_=gfx::ImageSkia::CreateFromBitmap(layer.GetBitmap(),scale);
   backdrop_tokens_=tokens_;backdrop_mode_=mode_;backdrop_size_=size();backdrop_scale_=scale;
  }
  canvas->DrawImageInt(backdrop_,0,0);
  // A card reads as a card on a theme whose gradient is the page's own colour by a hairline in the text's colour. No fill over the backdrop: what is on the card is drawn for the sidebar's.
  cc::PaintFlags flags;flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);flags.setStrokeWidth(1);
  flags.setColor(SkColorSetA(tokens_.text,tokens_.increase_contrast?140:48));
  gfx::RectF edge(GetLocalBounds());edge.Inset(.5f);
  canvas->DrawRoundRect(edge,13.5f,flags);
 }
 private: ThemeTokens tokens_;std::string key_;
 AppearanceMode mode_=AppearanceMode::kSpectrum;
 gfx::ImageSkia backdrop_;ThemeTokens backdrop_tokens_;AppearanceMode backdrop_mode_=AppearanceMode::kSpectrum;gfx::Size backdrop_size_;float backdrop_scale_=0;
 base::RepeatingCallback<void(views::View*,const gfx::Point&)> show_;
 raw_ptr<views::ScrollView> list_=nullptr;raw_ptr<SidebarRowList> rows_=nullptr;raw_ptr<CardFavorites> favorites_=nullptr;
 base::OneShotTimer label_colors_due_;
 std::vector<base::RepeatingCallback<void(const ThemeTokens&)>> restyle_;
 std::vector<base::RepeatingCallback<void(bool)>> compact_cbs_;
 bool compact_=false;
};
BEGIN_METADATA(SpaceCard)
END_METADATA
// A button that is its text alone.
class CardTitleButton : public views::LabelButton {
 METADATA_HEADER(CardTitleButton,views::LabelButton)
 public:
 CardTitleButton(PressedCallback callback,const std::u16string& text,int size_delta,gfx::Font::Weight weight):views::LabelButton(std::move(callback),text) {
  SetBorder(nullptr);SetMinSize(gfx::Size());
  SetTextSubpixelRenderingEnabled(false);
  label()->SetAutoColorReadabilityEnabled(false);
  label()->SetFontList(label()->font_list().DeriveWithSizeDelta(size_delta).DeriveWithWeight(weight));
  label()->SetElideBehavior(gfx::ELIDE_TAIL);
  SetHorizontalAlignment(gfx::ALIGN_LEFT);
  SetFocusBehavior(FocusBehavior::ALWAYS);
 }
};
BEGIN_METADATA(CardTitleButton)
END_METADATA
// The Space's title on its card, as at the top of the sidebar (space_menu.cc SpaceTitleRow, with the sizes both have from space_title_row_policy.h): its emoji and its name, the whole row highlighted
// under the pointer and while the keyboard is in it, with "⋯" at its end then. Here the name is a button that shows the Space, and the emoji one that opens the icon picker.
class CardTitleRow : public views::View, public views::ViewObserver {
 METADATA_HEADER(CardTitleRow,views::View)
 public:
 CardTitleRow(const std::u16string& icon,const std::u16string& name,views::Button::PressedCallback pick,views::Button::PressedCallback show,base::RepeatingCallback<void(views::View*)> options,const ThemeTokens& tokens) {
  SetNotifyEnterExitOnChild(true);
  auto* layout=SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
    gfx::Insets::TLBR(kSpaceTitleTop,kSpaceTitleStart,kSpaceTitleBottom,kSpaceTitleEnd),kSpaceTitleGap));
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  icon_=Add(std::move(pick),icon,kSpaceTitleIconDelta,gfx::Font::Weight::NORMAL);
  name_=Add(std::move(show),name,kSpaceTitleNameDelta,gfx::Font::Weight::SEMIBOLD);
  layout->SetFlexForView(name_,1);
  options_=Add(base::RepeatingClosure(),u"⋯",0,gfx::Font::Weight::NORMAL);
  options_->SetPreferredSize(gfx::Size(kSpaceTitleOptionsWidth,kSpaceTitleOptionsHeight));
  options_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
  options_->SetCallback(base::BindRepeating([](base::RepeatingCallback<void(views::View*)> open,views::View* button){open.Run(button);},std::move(options),base::Unretained(options_.get())));
  SetTokens(tokens);
 }
 views::LabelButton* icon() { return icon_; }
 views::LabelButton* name() { return name_; }
 views::LabelButton* options() { return options_; }
 void SetTokens(const ThemeTokens& tokens) { tokens_=tokens;Update(); }
 void OnMouseEntered(const ui::MouseEvent&) override { hot_=true;Update(); }
 void OnMouseExited(const ui::MouseEvent&) override { hot_=false;Update(); }
 // views::ViewObserver: the keyboard came to one of its buttons, or left it.
 void OnViewFocused(views::View*) override { Update(); }
 void OnViewBlurred(views::View*) override { Update(); }
 void OnViewIsDeleting(views::View* view) override { focus_.RemoveObservation(view); }
 void OnPaintBackground(gfx::Canvas* canvas) override {
  if(!Active()) return;
  cc::PaintFlags flags;flags.setAntiAlias(true);
  flags.setColor(SkColorSetA(tokens_.tab_text,SplitRowHoverAlpha(tokens_.increase_contrast)));
  gfx::RectF row(GetLocalBounds());
  row.Inset(gfx::InsetsF::TLBR(kSpaceTitleHighlightTop,0,kSpaceTitleHighlightBottom,0));
  canvas->DrawRoundRect(row,kSpaceTitleRowRadius,flags);
 }
 private:
 views::LabelButton* Add(views::Button::PressedCallback callback,const std::u16string& text,int delta,gfx::Font::Weight weight) {
  auto* button=AddChildView(std::make_unique<CardTitleButton>(std::move(callback),text,delta,weight));
  focus_.AddObservation(button);
  return button;
 }
 bool Active() const { return SpaceTitleRowActive(hot_,icon_->HasFocus() || name_->HasFocus() || options_->HasFocus(),/*menu_open=*/false); }
 void Update() {
  if(!options_) return;
  const SkColor ink=SkColor(tokens_.tab_text);
  for(auto* button:{icon_.get(),name_.get()}) {button->SetEnabledTextColors(ink);button->SetTextColor(views::Button::STATE_DISABLED,ink);}
  options_->SetEnabledTextColors(Active()?ink:SkColorSetA(ink,0));
  options_->SetTextColor(views::Button::STATE_DISABLED,Active()?ink:SkColorSetA(ink,0));
  SchedulePaint();
 }
 ThemeTokens tokens_;bool hot_=false;
 raw_ptr<views::LabelButton> icon_=nullptr,name_=nullptr,options_=nullptr;
 base::ScopedMultiSourceObservation<views::View,views::ViewObserver> focus_{this};
};
BEGIN_METADATA(CardTitleRow)
END_METADATA
// The Spaces page: the cards' board and, after it, the + button (New Space). It is
// as wide as the cards and the + need, up to what the browser layout allocates
// (spaces_page_policy.h); the cards shrink before the board scrolls sideways.
// The page keeps its scroll position and its focus when it is rebuilt.
struct SpacesPageState {
 float scroll_x=0;
 std::string focus;
 std::map<std::string,float> card_scroll;  // Each card's list, up and down, by (Profile, Space).
 std::set<std::string> folded;  // The Snoozed sections folded on the cards (SpaceCard::FolderKey); not saved. (A folder is open or shut as the sidebar has it.)
};
// A soft shadow under the lifted card, on a layer of its own (the card's layer clips to its rounded corners, so it cannot cast one).
class SpaceCardShadow : public views::View {
 METADATA_HEADER(SpaceCardShadow,views::View)
 public:
 SpaceCardShadow() {
  SetPaintToLayer();layer()->SetFillsBoundsOpaquely(false);
  SetCanProcessEventsWithinSubtree(false);
  SetProperty(views::kViewIgnoredByLayoutKey,true);
  GetViewAccessibility().SetIsIgnored(true);
 }
 void OnPaint(gfx::Canvas* canvas) override {
  // Layers of faint black, the widest first.
  for(int i=0;i<kBlur;++i) {
   cc::PaintFlags flags;flags.setAntiAlias(true);flags.setColor(SkColorSetARGB(10,0,0,0));
   gfx::RectF rect(GetLocalBounds());rect.Inset(float(i));rect.Offset(0,3);
   canvas->DrawRoundRect(rect,14+float(kBlur-i),flags);
  }
 }
 static constexpr int kBlur=10;
};
BEGIN_METADATA(SpaceCardShadow)
END_METADATA
// The lifted copy of a row (or of a Favorite's tile) that follows the pointer while it is dragged: its icon and title on a small card and, when it cannot be dropped where the pointer is, why;
// over the Favorites, a tile as the grid has them.
class SpaceRowGhost : public views::View {
 METADATA_HEADER(SpaceRowGhost,views::View)
 public:
 SpaceRowGhost(const ui::ImageModel& icon,const std::u16string& title,const ThemeTokens& tokens):tokens_(tokens),icon_(icon) {
  SetPaintToLayer();layer()->SetFillsBoundsOpaquely(false);
  SetCanProcessEventsWithinSubtree(false);
  SetProperty(views::kViewIgnoredByLayoutKey,true);
  GetViewAccessibility().SetIsIgnored(true);
  SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,gfx::Insets::VH(5,10),2));
  auto* row=AddChildView(std::make_unique<views::View>());
  auto* row_layout=row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),8));
  row_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  auto* image=row->AddChildView(std::make_unique<views::ImageView>());
  image->SetImage(icon);
  auto* label=row->AddChildView(std::make_unique<views::Label>(title));
  label->SetSubpixelRenderingEnabled(false);label->SetAutoColorReadabilityEnabled(false);label->SetEnabledColor(SkColor(tokens.panel_text));
  label->SetElideBehavior(gfx::ELIDE_TAIL);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  row_layout->SetFlexForView(label,1);
  reason_=AddChildView(std::make_unique<views::Label>());
  reason_->SetFontList(gfx::FontList().DeriveWithSizeDelta(-2));
  reason_->SetSubpixelRenderingEnabled(false);reason_->SetAutoColorReadabilityEnabled(false);reason_->SetEnabledColor(SkColor(tokens.panel_dim));
  reason_->SetHorizontalAlignment(gfx::ALIGN_LEFT);reason_->SetVisible(false);
 }
 // Says why the row cannot go where the pointer is (empty: it can). True when the size changed.
 // Over the Favorites it is a tile with the icon alone, of the size the grid has opened for it (nullopt: a row again). True when that changed.
 bool SetTile(std::optional<gfx::Size> tile) {
  if(tile_==tile) return false;
  tile_=tile;
  for(views::View* child:children()) child->SetVisible(!tile_ && (child!=reason_ || !reason_->GetText().empty()));
  InvalidateLayout();SchedulePaint();
  return true;
 }
 const std::optional<gfx::Size>& tile() const { return tile_; }
 bool SetReason(const std::u16string& text) {
  if(reason_->GetText()==text) return false;
  reason_->SetText(text);reason_->SetVisible(!text.empty());
  InvalidateLayout();
  return true;
 }
 void OnPaintBackground(gfx::Canvas* canvas) override {
  if(tile_) {
   PaintFavoriteDragTile(canvas,gfx::RectF(GetLocalBounds()),SkColor(tokens_.tab_selected),SkColor(tokens_.tab_selected_text),icon_.IsEmpty() || !GetColorProvider()?gfx::ImageSkia():icon_.Rasterize(GetColorProvider()));
   return;
  }
  cc::PaintFlags flags;flags.setAntiAlias(true);
  flags.setColor(SkColorSetA(tokens_.panel,244));
  const gfx::RectF bounds(GetLocalBounds());
  canvas->DrawRoundRect(bounds,8,flags);
  flags.setStyle(cc::PaintFlags::kStroke_Style);flags.setStrokeWidth(1);
  flags.setColor(SkColorSetA(tokens_.panel_text,reason_->GetVisible()?90:40));
  gfx::RectF inner=bounds;inner.Inset(.5f);
  canvas->DrawRoundRect(inner,8,flags);
 }
 private:
 ThemeTokens tokens_;raw_ptr<views::Label> reason_=nullptr;
 ui::ImageModel icon_;std::optional<gfx::Size> tile_;
};
BEGIN_METADATA(SpaceRowGhost)
END_METADATA
// Where a dragged row would land: a line between two rows, or an outline round the folder it would go into (the sidebar's own marks, drop_mark.h).
class BoardDropMark : public views::View {
 METADATA_HEADER(BoardDropMark,views::View)
 public:
 BoardDropMark() {
  SetPaintToLayer();layer()->SetFillsBoundsOpaquely(false);
  SetCanProcessEventsWithinSubtree(false);
  SetProperty(views::kViewIgnoredByLayoutKey,true);
  GetViewAccessibility().SetIsIgnored(true);
  SetVisible(false);
 }
 void ShowLine(const gfx::Rect& bounds,SkColor color) { Show(bounds,color,/*outline=*/false); }
 void ShowOutline(const gfx::Rect& bounds,SkColor color) { Show(bounds,color,/*outline=*/true); }
 void Hide() { SetVisible(false); }
 void OnPaint(gfx::Canvas* canvas) override {
  if(outline_) PaintDropOutline(canvas,size(),color_); else PaintDropLine(canvas,size(),color_);
 }
 private:
 void Show(const gfx::Rect& bounds,SkColor color,bool outline) {
  color_=color;outline_=outline;
  SetBoundsRect(bounds);SetVisible(true);SchedulePaint();
 }
 SkColor color_=SK_ColorWHITE;bool outline_=false;
};
BEGIN_METADATA(BoardDropMark)
END_METADATA
// The tab strips of the open windows, watched for the changes that show on a card's rows without the rows changing: the page in front, and a pin's or a Today tab's title or icon (the
// page repaints those rows; nothing is built again). Which pins and folders there are comes from the pokes the page has always had (preferences, windows, Profiles); which Today tabs
// there are comes from here: a tab that came, went, moved, was replaced or changed section in a strip is told to `today_changed` with that strip.
class SpacesTabFeed : public TabStripModelObserver {
 public:
  // `changed`: anything but `spoke`, which is what one tab says (its title, icon, sound, ...).
  SpacesTabFeed(base::RepeatingCallback<void(DirtyKind)> changed,base::RepeatingCallback<void(TabStripModel*)> today_changed,base::RepeatingCallback<void(tabs::TabInterface*)> spoke,
                base::RepeatingCallback<void(TabStripModel*)> gone)
    :changed_(std::move(changed)),today_changed_(std::move(today_changed)),spoke_(std::move(spoke)),gone_(std::move(gone)) {}
  // Watches every normal window's tab strip that is not watched yet.
  void Sync() {
   ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if(browser->GetType()!=BrowserWindowInterface::TYPE_NORMAL) return true;
    TabStripModel* model=browser->GetTabStripModel();
    // (a TabStripModelObserver takes itself off the strips it watches as it is deleted; Chromium forbids a scoped observation of a tab strip)
    if(model && observed_.emplace(model,model->IndexOfFirstNonPinnedTab()).second) model->AddObserver(this);
    return true;
   });
  }
  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* model,const TabStripModelChange& change,const TabStripSelectionChange& selection) override {
   // A change that touches the pinned tabs changes which pinned rows there are: the number of pinned tabs differs, or a pinned tab was moved or replaced. A Today tab that came, went or
   // moved changes the Today rows of the cards of this strip's window (today_changed); one that came or went may also open or close a pin's page in this window (its "-" or "x"), which
   // repaints rows.
   const int pinned=model->IndexOfFirstNonPinnedTab();
   const auto seen=observed_.find(model);
   bool structure=seen!=observed_.end() && seen->second!=pinned;
   bool today=structure;
   if(seen!=observed_.end()) seen->second=pinned;
   switch(change.type()) {
    case TabStripModelChange::kMoved:
     structure=structure || change.GetMove()->from_index<pinned || change.GetMove()->to_index<pinned;
     // (a move among the pinned tabs only leaves Today as it was)
     today=today || change.GetMove()->from_index>=pinned || change.GetMove()->to_index>=pinned;
     break;
    case TabStripModelChange::kReplaced:
     structure=structure || change.GetReplace()->index<pinned;
     today=today || change.GetReplace()->index>=pinned;
     break;
    case TabStripModelChange::kInserted:
    case TabStripModelChange::kRemoved:
     today=true;
     break;
    default:
     break;
   }
   if(structure) changed_.Run(DirtyKindOf(OutlineEvent::kTabMoved));
   else if(change.type()==TabStripModelChange::kInserted || change.type()==TabStripModelChange::kRemoved) changed_.Run(DirtyKindOf(OutlineEvent::kTabLoading));
   if(today && today_changed_) today_changed_.Run(model);
   if(selection.active_tab_changed() || selection.selection_changed()) changed_.Run(DirtyKindOf(OutlineEvent::kSelection));
  }
  // A tab pinned or unpinned: its row comes or goes.
  // (Pinning the first Today tab or unpinning the last pin moves nothing, so the strips' counts are read again here, or a later change would be compared with a stale one.)
  void OnTabPinnedStateChanged(tabs::TabHandle) override {
   for(auto& [strip,count]:observed_) {
    count=strip->IndexOfFirstNonPinnedTab();
    // (the tab joined Today or left it, in some strip)
    if(today_changed_) today_changed_.Run(strip.get());
   }
   changed_.Run(DirtyKindOf(OutlineEvent::kTabPinnedChanged));
  }
  void OnTabChangedAt(tabs::TabInterface* tab,TabChangeType type) override {
   // A page loading changes nothing a row says. A pin's or a Today tab's title and icon repaint its row (the rows are not built again).
   // (but whether a pin in a folder is loaded, which decides whether the folder keeps it in view while it is shut; and the red dot, which a page does not show while it is loading)
   if(!tab || (type==TabChangeType::kLoadingOnly && (!tab->IsPinned() || TabFolder(tab->GetContents()).empty()) && !TabWantsAttention(tab))) return;
   spoke_.Run(tab);
  }
  void OnTabStripModelDestroyed(TabStripModel* model) override {
   observed_.erase(model);
   if(gone_) gone_.Run(model);
  }
 private:
  base::RepeatingCallback<void(DirtyKind)> changed_;
  base::RepeatingCallback<void(TabStripModel*)> today_changed_;
  base::RepeatingCallback<void(tabs::TabInterface*)> spoke_;
  base::RepeatingCallback<void(TabStripModel*)> gone_;
  std::map<raw_ptr<TabStripModel>,int> observed_;  // each strip watched, and how many of its tabs were pinned
};
// The board scrolls sideways only: on Windows a mouse wheel moves it too.
class BoardScrollView : public views::ScrollView {
 METADATA_HEADER(BoardScrollView,views::ScrollView)
 public:
#if BUILDFLAG(IS_WIN)
 bool OnMouseWheel(const ui::MouseWheelEvent& event) override {
  if(!contents()) return false;
  const float limit=std::max(0,contents()->width()-GetVisibleRect().width());
  const gfx::PointF before=CurrentOffset();
  const float x=std::clamp(before.x()-SidewaysWheelDelta(event.x_offset(),event.y_offset()),0.f,limit);
  if(x==before.x()) return false;
  ScrollToOffset(gfx::PointF(x,before.y()));
  return true;
 }
#endif
};
BEGIN_METADATA(BoardScrollView)
END_METADATA
// A card's list: a wheel it cannot use goes on to the board.
class BoardListScrollView : public views::ScrollView {
 METADATA_HEADER(BoardListScrollView,views::ScrollView)
 public:
#if BUILDFLAG(IS_WIN)
 bool OnMouseWheel(const ui::MouseWheelEvent& event) override {
  if(!contents() || !ListKeepsWheel(event.x_offset(),event.y_offset(),CurrentOffset().y(),contents()->height(),GetVisibleRect().height())) return false;
  return views::ScrollView::OnMouseWheel(event);
 }
#endif
};
BEGIN_METADATA(BoardListScrollView)
END_METADATA
// The lifted card is about 3% larger than its place.
constexpr float kCardLiftScale=1.03f;
constexpr auto kCardSlide=base::Milliseconds(150);
constexpr int kCardInset=12;         // round a card's column: what the sidebar keeps at its sides
constexpr int kCardFavoriteRows=5;   // the most rows of Favorites a card shows without scrolling them
class SpacesPage : public views::View, public ui::EventObserver, public views::WidgetObserver {
 METADATA_HEADER(SpacesPage,views::View)
 public:
 explicit SpacesPage(BrowserWindowInterface* browser):window_(browser->GetWeakPtr()) {
  profiles_=std::make_unique<LibraryProfileObserver>(base::BindRepeating(&SpacesPage::PrefsChanged,weak_.GetWeakPtr()));
  feed_=std::make_unique<SpacesTabFeed>(base::BindRepeating(&SpacesPage::TabsChanged,weak_.GetWeakPtr()),base::BindRepeating(&SpacesPage::TodayChanged,weak_.GetWeakPtr()),
    base::BindRepeating(&SpacesPage::TabSpoke,weak_.GetWeakPtr()),
    base::BindRepeating([](base::WeakPtr<SpacesPage> self,TabStripModel* strip) {if(self) self->today_epochs_.erase(strip);},weak_.GetWeakPtr()));
  feed_->Sync();
  // The time left on the snoozed rows counts down, and a pin comes due while the page is open: looked at as slowly as the sidebar's own Snoozed section is (CheckSnoozed).
  snooze_tick_.Start(FROM_HERE,base::Seconds(20),this,&SpacesPage::CheckSnoozed);
  auto scroll=std::make_unique<BoardScrollView>();
  scroll->SetBackgroundColor(std::nullopt);scroll->SetUseContentsPreferredSize(true);
  // A bar that stays: the sideways scroll must be seen. The cards' own lists scroll up and down.
  // Crescent's own bar (not one painted through NativeTheme): it stays in view while the cards overflow.
  crescent::UseShownHorizontalScrollBar(scroll.get());
  scroll->SetDrawOverflowIndicator(false);  // (the line at the scroller's edge)
  scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kEnabled);
  scroll->SetVerticalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
  auto board=std::make_unique<views::View>();
  board->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets::VH(20,kSpacesBoardInset),kSpacesCardGap));
  strip_=board.get();
  scroll->SetContents(std::move(board));
  scroller_=AddChildView(std::move(scroll));
  // Always reachable: a sibling after the board, on the trailing edge.
  auto add_container=std::make_unique<views::View>();
  auto* add_layout=add_container->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
  add_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
  auto* add=add_container->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating([](Window w){if(w) chrome::ExecuteCommand(w.get(),kCreateSpaceCommand);},window_),u"＋"));
  add->SetPreferredSize(gfx::Size(kSpacesAddWidth,kSpacesAddWidth));add->SetBorder(views::CreateEmptyBorder(gfx::Insets(2)));add->SetTextSizeDelta(10);add->SetSelected(true);
  add->GetViewAccessibility().SetName(u"New Space");
  Track("add",add);
  add_=AddChildView(std::move(add_container));
 }
 views::View* strip() { return strip_; }
 base::WeakPtr<SpacesPage> GetWeak() { return weak_.GetWeakPtr(); }
 // The Snoozed sections folded on the cards (kept while the page is rebuilt, never saved).
 void SetFolded(std::set<std::string> folded) { folded_=std::move(folded); }
 const std::set<std::string>& folded() const { return folded_; }
 // The line over a card's snoozed pins was clicked: the section folds or unfolds here.
 void ToggleSnoozed(SpaceCard* card,const std::string& section) {
  const std::string key=card->FolderKey(section);
  if(!folded_.erase(key)) folded_.insert(key);
  card->ApplyOpen(folded_);
 }
 // A Space's look changed (previewed, saved, or its Profile's theme): the cards painted with another look take the new one.
 void LooksMayHaveChanged() {
  TRACE_EVENT0("views", "Crescent.Library.LooksMayHaveChanged");
  auto* manager=g_browser_process->profile_manager();
  if(!manager) return;
  for(const auto& slot:cards_) {
   auto* profile=manager->GetProfileByPath(slot.entry.profile);
   // Only the card whose look changed is painted again (a preview changes it at every step of a colour drag).
   if(!profile) continue;
   const ThemeTokens tokens=SpaceThemeTokens(profile,slot.entry.space);
   if(tokens!=slot.card->tokens()) slot.card->SetTokens(tokens);
   slot.card->SetMode(ReadThemeSettings(profile->GetOriginalProfile()->GetPrefs()).prism_mode);
  }
 }
 // A control a rebuilt page gives the keyboard back to, by a key that names it.
 void Track(const std::string& key,views::View* view) { tracked_.emplace_back(key,view); }
 void TrackScroll(const std::string& key,views::ScrollView* scroll) { scrolls_.emplace_back(key,scroll); }
 // The row as the Space bar shows it now (what a card's move is saved against), and each card with its place in it and its drag handle.
 void SetRow(std::vector<SpaceRowEntry> row) { row_=std::move(row); }
 void AddCard(SpaceCard* card,SpaceRowEntry entry,views::Button* handle,Window window,std::string signature,std::string key) { cards_.push_back({card,std::move(entry),handle,std::move(window),std::move(signature),std::move(key)}); }
 // Once every card is in: the handles that can move a card are enabled (a lone card has nowhere to go; see space_card_footer_policy.h).
 void EnableHandles() {
  for(const auto& slot:cards_) slot.handle->SetEnabled(CanMove(slot));
 }
 // An arrow key on a card's handle: the card moves one place, saved as a drag of its icon in the Space bar is.
 void MoveByKey(const SpaceCard* card,bool right_arrow) {
  const auto index=IndexOf(card);
  if(!index || !CanMove(cards_[*index])) return;
  const auto target=SpaceCardKeyTarget(*index,cards_.size(),right_arrow,base::i18n::IsRTL());
  if(target) Save(*index,*target);
 }
 // Another part of the browser (a sync, a pref, a Profile) wants the page built again: not while a card is held (a drag would lose its handle), but
 // once the press is over (Queue). RebuildLibrarySpaces is the one that rebuilds.
 void RequestRefresh() { Queue(); }
 // The cards' snoozed rows looked at: the time left on each is read again (a repaint of the rows that changed), and a card whose Space's sleeping pins differ from the ones its list shows (one was
 // snoozed, woke, came due or moved to another Space) is built again, that card alone (its stamp has a count of these). Called by the slow tick, by the browser when a pin's state changed
 // (RefreshSpacesSnoozed), and after the page itself woke something.
 void CheckSnoozed() {
  TRACE_EVENT0("views","Crescent.Library.CheckSnoozed");
  bool changed=false;
  for(const auto& slot:cards_) {
   SidebarRowList* list=slot.card->row_list();
   Profile* profile=list?list->profile().get():nullptr;
   if(!list || !profile || !slot.window) continue;
   list->RefreshSnoozed();
   std::vector<SnoozedPinFact> shown,now;
   for(const auto& row:list->rows()) if(row.kind==SpaceOutlineRow::Kind::kSnoozed) shown.push_back({row.id,row.snooze_until_ms});
   for(const auto& row:SpaceSnoozedOutline(profile,slot.window.get(),slot.entry.space)) if(row.kind==SpaceOutlineRow::Kind::kSnoozed) now.push_back({row.id,row.snooze_until_ms});
   if(SnoozedSignature(shown)==SnoozedSignature(now)) continue;
   ++snooze_epochs_[slot.key];
   changed=true;
  }
  if(changed) Dirty(DirtyKind::kStructure);
 }
 // What a card's rows are built from, as it is now: the Space's folders and the registry (preferences), the tabs (an epoch that counts the changes that touched the pinned tabs, and every
 // refresh asked for from outside; and, for Today, one for each window's tab strip that counts its unpinned tabs coming, going and moving), and the window the card acts through. A refresh
 // builds again only the cards whose stamp differs from the one they were built with; a title, an icon or the page in front is not in it (RefreshFacts repaints those rows).
 std::string InputsStamp(Profile* profile,BrowserWindowInterface* target,const std::string& space,const std::string& card_key) const {
  auto* prefs=profile->GetPrefs();
  std::string out;
  if(const auto* folders=prefs->GetDict(kSidebarFoldersPref).FindList("folders"))
   for(const auto& value:*folders) {
    const auto* record=value.GetIfDict();
    const auto* in=record?record->FindString("space_id"):nullptr;
    if(in && *in==space) if(const auto json=base::WriteJson(*record)) out+=*json+"\n";
   }
  if(const auto json=base::WriteJson(prefs->GetDict(kWorkspaceRegistryPref))) out+=*json;
  // (whether the records as a whole are valid decides whether the Space's folders show at all)
  out+=IsValidSidebarFolders(prefs->GetDict(kSidebarFoldersPref),prefs->GetDict(kWorkspaceRegistryPref))?"|v":"|x";
  // (a Space's Today is its window's: the card is built again when that window's unpinned tabs came, went or moved, not for another window's)
  const auto today=target?today_epochs_.find(target->GetTabStripModel()):today_epochs_.end();
  // (its snoozed pins are this card's own: CheckSnoozed counts a change in them for this card alone)
  const auto snoozed=snooze_epochs_.find(card_key);
  // (the sizes its Profile has chosen for its rows)
  const SidebarMetrics sizes=ReadSidebarMetrics(prefs);
  out+="|"+std::to_string(sizes.row_height)+"/"+std::to_string(sizes.row_gap);
  return out+"|"+std::to_string(tabs_epoch_)+(target?"|w"+std::to_string(target->GetSessionID().id())+"|t"+std::to_string(today!=today_epochs_.end()?today->second:0):"|n")+
    "|z"+std::to_string(snoozed!=snooze_epochs_.end()?snoozed->second:0);
 }
 void SetInputs(const std::string& card_key,std::string stamp) { inputs_[card_key]=std::move(stamp); }
 bool CardsCompact() const { return SpaceCardChipCompact(card_width_); }
 const std::string& Inputs(const std::string& card_key) { return inputs_[card_key]; }
 // The cards whose Space changed made again, the others left as they are; false when the page has to be built again (RebuildLibrarySpaces). Defined after the cards' builder.
 bool RefreshCards();
 // Whether a drag of the handle is under way (the grabbing cursor).
 bool Dragging() const { return drag_.has_value(); }
 // The left button went down on a card's handle. Until its release, or its capture is lost, the page is not rebuilt under it (the handle would be
 // deleted), and the window ceasing to be the active one calls the press off.
 void Press() {
  EndPress();
  pressed_=true;
  if(views::Widget* window=GetWidget()?GetWidget()->GetPrimaryWindowWidget():nullptr) active_window_.Observe(window);
 }
 // The press is over: a drag still under way is called off, and a rebuild that waited is made.
 void EndPress() {
  Finish(/*drop=*/false);
  FinishRow(/*drop=*/false);
  pressed_=spent_=false;
  active_window_.Reset();
  if(std::exchange(rebuild_owed_,false)) Dirty(DirtyKind::kNone);
 }
 // Starts a drag of the card whose handle is `source`, pressed at `press` (the handle's coordinates), once the pointer has moved far enough, or moves
 // the one under way: true while a drag has the event.
 bool Drag(const SpaceCard* card,views::View* source,const gfx::Point& press,const ui::MouseEvent& event) {
  if(spent_) return true;
  if(!drag_) {
   if(!event.IsOnlyLeftMouseButton() || !views::View::ExceededDragThreshold(event.location()-press)) return false;
   const auto index=IndexOf(card);
   if(!index || !Lift(*index,ScreenPoint(source,press))) return false;
  }
  if(!drag_->canceled) Follow(ScreenPoint(source,event.location()));
  return true;
 }
 // The button is up: true when there was a drag, or the press was called off, so it is not a click.
 bool Release(views::View* source,const ui::MouseEvent& event) {
  const bool spent=spent_ || drag_;
  if(drag_) {
   if(!drag_->canceled) Follow(ScreenPoint(source,event.location()));
   Finish(/*drop=*/true);
  }
  EndPress();
  return spent;
 }
 // views::WidgetObserver: another app or window took the front. macOS may keep the mouse capture here, so the release still arrives: it must not save.
 void OnWidgetActivationChanged(views::Widget*,bool active) override {
  if(active || !pressed_) return;
  spent_=true;
  Finish(/*drop=*/false);
  // A row dragged: it goes back too, and the release that may still come drops nothing (it could be a move to another Profile).
  if(row_drag_) row_drag_->canceled=true;
  FinishRow(/*drop=*/false);
 }
 void OnWidgetDestroying(views::Widget*) override { active_window_.Reset(); }
 // Out of the window, no release will come.
 void RemovedFromWidget() override { EndPress(); }
 // Hidden (the sidebar hidden by its key, the floating card gone): Views gives a hidden view no release, so the press is called off now.
 void VisibilityChanged(views::View*,bool visible) override {
  if(visible || !pressed_) return;
  EndPress();
  spent_=true;
 }
 // ui::EventObserver: Esc puts the card back.
 using views::View::OnEvent;
 void OnEvent(const ui::Event& event) override {
  if((!drag_ && !row_drag_) || !event.IsKeyEvent() || event.AsKeyEvent()->key_code()!=ui::VKEY_ESCAPE) return;
  if(row_drag_) {
   // The row goes back at once; the release is then neither a click nor a drop.
   row_drag_->canceled=true;spent_=true;row_scroll_timer_.Stop();
   if(mark_) mark_->Hide();
   HideDropMark();
   EndFavoritesDrag();
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpacesPage> self) {
    if(self) self->FinishRow(/*drop=*/false);
   },weak_.GetWeakPtr()));
   return;
  }
  // Put back at once; the handle's release is then neither a click nor a drop. (Not inside the monitor's own callback: ending the drag deletes the monitor.)
  drag_->canceled=true;spent_=true;scroll_timer_.Stop();
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpacesPage> self) {
   if(self) self->Finish(/*drop=*/false);
  },weak_.GetWeakPtr()));
 }
 // A row of a card is dragged (pressed at `press`, the row's coordinates): true while the drag has the event. False: a press that is no drag (yet). Defined after the row's class.
 bool DragRow(views::View* row,SpaceCard* card,const gfx::Point& press,const ui::MouseEvent& event);
 // The button is up: true when there was a drag, so it is not a click.
 bool ReleaseRow(views::View* row,const ui::MouseEvent& event);
 SpacesPageState State() {
  // Rebuilt again before the posted restore ran: what it was going to restore still stands.
  if(restore_) {
   SpacesPageState kept=*restore_;
   kept.folded=folded_;
   return kept;
  }
  SpacesPageState state;
  for(const auto& [key,scroll]:scrolls_) state.card_scroll[key]=scroll->CurrentOffset().y();
  state.scroll_x=scroller_->CurrentOffset().x();
  state.folded=folded_;
  views::View* focused=GetFocusManager()?GetFocusManager()->GetFocusedView():nullptr;
  for(const auto& [key,view]:tracked_) if(view==focused) state.focus=key;
  // A row of a card's list: named by its card and its key (the rows are built and given back as the list scrolls, so no view stands for it).
  for(const auto& slot:cards_)
   if(auto* list=slot.card->row_list()) if(const std::string row=list->FocusedKey();!row.empty()) state.focus="row:"+slot.key+"/"+row;
  for(const auto& slot:cards_) if(const std::string id=slot.card->favorites()->FocusedId();!id.empty()) state.focus="favorite:"+slot.key+"/"+id;
  return state;
 }
 // What the page it replaces had; applied once the page has been laid out.
 void Restore(const SpacesPageState& state) {
  restore_=state;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce(&SpacesPage::ApplyRestore,weak_.GetWeakPtr()));
 }
 // The same, now: the window has just been given its place and size.
 void RestoreNow(const SpacesPageState& state) {
  restore_=state;
  ApplyRestore();
 }
 // The card of a Space, by its key ("<Profile>/<Space>"); null: none.
 SpaceCard* CardOf(const std::string& key) const {
  for(const auto& slot:cards_) if(slot.key==key) return slot.card;
  return nullptr;
 }
 // The window that card acts through (null: its Profile has none); nullopt: no such card.
 std::optional<Window> WindowOf(const std::string& key) const {
  for(const auto& slot:cards_) if(slot.key==key) return slot.window;
  return std::nullopt;
 }
 // The row of a folder of the card `key` is scrolled to when it is not in view (its name is about to be typed in it).
 void RevealFolder(const std::string& key,const std::string& folder) {
  SpaceCard* card=CardOf(key);
  SidebarRowList* list=card?card->row_list():nullptr;
  if(!list) return;
  for(size_t i=0;i<list->rows().size();++i) {
   if(list->rows()[i].kind!=SpaceOutlineRow::Kind::kFolder || list->rows()[i].id!=folder) continue;
   if(const SidebarRowView* view=list->ViewFor(i);!view || view->GetVisibleBounds().height()<view->height()) list->ScrollToKey(list->keys()[i]);
   return;
  }
 }
 gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override {
  const auto fit=SpacesPageFit(int(cards_.size()),0);
  return gfx::Size(fit.panel-kSpacesRailWidth-kSpacesRailGap,600);
 }
 void Layout(PassKey) override {
  const auto fit=SpacesPageFit(int(cards_.size()),width()+kSpacesRailWidth+kSpacesRailGap);
  if(fit.card!=card_width_) {
   card_width_=fit.card;
   for(const auto& slot:cards_) {slot.card->SetPreferredSize(gfx::Size(card_width_,1));slot.card->SetCompact(SpaceCardChipCompact(card_width_));}
   strip_->InvalidateLayout();
  }
  const int board=std::max(0,width()-kSpacesAddGap-kSpacesAddWidth);
  // Logical bounds: the view mirrors them itself in a right-to-left window.
  scroller_->SetBoundsRect(gfx::Rect(0,0,board,height()));
  add_->SetBoundsRect(gfx::Rect(board+kSpacesAddGap,0,std::min(kSpacesAddWidth,width()),height()));
 }
 private:
 struct CardSlot {raw_ptr<SpaceCard> card;SpaceRowEntry entry;raw_ptr<views::Button> handle;Window window;std::string signature,key;};  // `window`: a normal window of the card's Profile (none: it has none open)
 // Asked for by the rest of the browser, or after a drop: the tabs may have changed too.
 void Queue() { ++tabs_epoch_;Dirty(DirtyKind::kStructure); }
 // Unpinned tabs of a strip came, went, moved or changed section (SpacesTabFeed): the Today rows of the cards of that strip's window are built again, no other card is.
 void TodayChanged(TabStripModel* strip) {
  ++today_epochs_[strip];
  Dirty(DirtyKind::kStructure);
 }
 // A preference, a window or a Profile changed (LibraryProfileObserver): the tabs did not.
 void PrefsChanged() { Dirty(DirtyKind::kStructure); }
 // The tab strips changed (SpacesTabFeed): a change that touched the pinned tabs is a new epoch of the tabs.
 void TabsChanged(DirtyKind kind) {
  if(DirtyBuildsRows(kind)) ++tabs_epoch_;
  any_spoke_=true;
  Dirty(kind);
 }
 // One tab says something else: only its rows and its tile are read again. (Titles change often, and a page may have the pins of several Profiles.)
 void TabSpoke(tabs::TabInterface* tab) {
  spoke_.insert(tab->GetHandle().raw_value());
  Dirty(DirtyKindOf(OutlineEvent::kTabTitle));
 }
 // Something changed: the Space's rows (structure: the cards' rows are built again and compared with what shows), or only what rows say (a title, the page in front: those rows are
 // repainted). Changes gathered before the pass merge into the strongest (sidebar_refresh_policy.h).
 void Dirty(DirtyKind kind) {
  dirty_=MergeDirty(dirty_,kind);
  // Not under a press or a drag, which holds a card's handle: once it is over.
  if(pressed_) {rebuild_owed_=true;return;}
  if(queued_) return;queued_=true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpacesPage> self) {
   if(!self) return;
   self->queued_=false;
   if(self->pressed_) {self->rebuild_owed_=true;return;}
   self->Flush();
  },weak_.GetWeakPtr()));
 }
 void Flush() {
  const DirtyKind kind=std::exchange(dirty_,DirtyKind::kNone);
  if(!window_) return;
  if(feed_) feed_->Sync();
  if(DirtyBuildsRows(kind)) {RebuildLibrarySpaces(window_.get());return;}
  TRACE_EVENT0("views","Crescent.Library.RefreshRowStates");
  const auto spoke=std::exchange(spoke_,{});
  const std::set<int64_t>* only=std::exchange(any_spoke_,false)?nullptr:&spoke;
  bool moved=false,kept=false;
  FavoritesNow favorites;
  for(const auto& slot:cards_) {
   if(auto* list=slot.card->row_list()) {
    // (those that spoke first, also when all are read: a new title may ask for another order, and a new icon is looked up)
    list->RefreshFacts(&spoke);
    if(!only) list->RefreshFacts();
    // What a shut folder keeps in view changed: the card's rows are built again (its stamp says so).
    if(list->TakeKeptStale()) {++snooze_epochs_[slot.key];kept=true;}
   }
   // A page that became a Favorite, or stopped being one, moves between the grid and the rows: that is more than what the rows say.
   if(!only) moved=RefreshFavorites(slot,favorites) || moved;
   slot.card->favorites()->RefreshFacts(spoke);
  }
  if(only) {
   moved=FavoriteCameOrWent(*only);
   BlankTabsFilled(*only);
  }
  if(moved) Queue();
  else if(kept) Dirty(DirtyKind::kStructure);
 }
 // The Favorites of each Profile, read once however many cards show them.
 using FavoritesNow=std::map<Profile*,std::vector<SpaceOutlineRow>>;
 // The card's Favorites read again: their titles, icons, dots and which is in front. True when there are others, or in another order.
 bool RefreshFavorites(const CardSlot& slot,FavoritesNow& now);
 // Whether one of these tabs is a Favorite and on no grid here, or is on one and no Favorite.
 bool FavoriteCameOrWent(const std::set<int64_t>& tabs) const;
 // An empty new tab has no row: once a page comes in one of these, its card's Today is built again.
 void BlankTabsFilled(const std::set<int64_t>& tabs);
 void ReplaceCard(size_t index,const SpaceRowEntry& slot,Profile* profile,BrowserWindowInterface* target,const base::DictValue& record);
 // Where the row dragged now would land (RowDragTarget in the sidebar): a place in a card's Space, or why it cannot go there.
 struct BoardTarget {
  bool valid=false;               // the pointer is on a place of a card's list
  size_t card=0;
  std::string list,before;bool first=false;  // the place among the Space's pinned rows, in that card's Space
  BoardReach reach=BoardReach::kSameSpace;
  std::u16string refusal;         // not empty: it cannot be dropped here
  bool favorites=false;int slot=0;  // the place is among the Favorites at the top of the card, `slot` of them before it; `tile`: its slot in the grid, on screen
  std::optional<gfx::Rect> tile;
  bool today=false;               // the place is in the card's Today: `list` and `before` are empty, and it goes before `today_before`, or after `today_after` (neither: Today has no other row)
  base::WeakPtr<tabs::TabInterface> today_before,today_after;
  base::WeakPtr<tabs::TabInterface> join,join_before;  // the pointer is over the middle of this page's row: the dragged page joins it in a split view, before `join_before` or last
  gfx::Rect join_row,join_shown;bool full=false;       // that row on screen, and what shows of it; `full`: it is a split view of four, which takes nothing
  std::optional<gfx::Rect> line,outline;  // on screen
 };
 struct RowDrag {
  size_t from=0;                  // the card it was lifted from
  SpaceOutlineRow row;            // the row (or the Favorite) under the press
  std::vector<SpaceOutlineRow> rows;  // everything that is dragged: `row`, or with it the window's other selected tabs, in the strip's order
  std::set<std::string> favorites;    // the identities of those that are Favorites
  std::set<std::pair<bool,std::string>> ids;  // of every one: whether it is a Today tab, and its id
  gfx::Point grab;                // where in the row it was held
  gfx::Point last;                // the pointer, on screen
  std::unique_ptr<views::ViewTracker> source;bool made_layer=false;
  bool not_carried=false;         // a page among them that another Profile cannot be given
  bool holds_snapshot=false;      // the row (or what is in the folder) holds a saved page: it cannot go to another Profile
  BoardTarget target;
  bool canceled=false;
  // What does not change while it is held, worked out once (the pointer asks at every step; the drop asks again): whether a card's Profile can be written, and how a folder fits in a list.
  std::map<base::FilePath,bool> writable;
  struct FolderFit {bool holds_split=false,into_itself=false,too_deep=false;};
  std::map<std::pair<size_t,std::string>,FolderFit> fits;  // by card and list
  int step_x=0,step_y=0;size_t scroll_card=0;bool scroll_grid=false;  // (up and down: the list of that card, or its Favorites)
 };
 bool LiftRow(views::View* view,SpaceCard* card,const gfx::Point& press);
 void FollowRow(const gfx::Point& point);
 BoardTarget ResolveRowTarget(const gfx::Point& point);
 // What is known of a drop on the card at `to`, whatever the place on it; and why it is refused ("": it is not). `list`: the folder it would go into, `ruled` when a rule sorts that.
 BoardDropFacts DropFacts(size_t to);
 std::u16string DropRefusal(BoardDropFacts facts,const std::string& list,bool ruled) const;
 void ShowRowTarget();
 void MoveGhost();
 void EndFavoritesDrag() { for(const auto& slot:cards_) slot.card->favorites()->EndDrag(); }
 std::vector<SpaceOutlineRow> DraggedWith(const CardSlot& slot,const SpaceOutlineRow& row) const;
 void FinishRow(bool drop);
 void RowScrollTick();
 struct CardDrag {
  std::vector<gfx::Rect> slots;    // The places of the cards as they show (mirrored in a right-to-left window),
  std::vector<gfx::Rect> places;   // and as the layout has them.
  std::vector<size_t> aimed;       // The place each card was last sent to.
  size_t from=0,to=0;
  int grab=0;                      // How far from its left edge the card was held.
  gfx::Point last;                 // The pointer, on screen.
  bool canceled=false;
 };
 static gfx::Point ScreenPoint(views::View* view,gfx::Point point) {
  views::View::ConvertPointToScreen(view,&point);
  return point;
 }
 std::optional<size_t> IndexOf(const SpaceCard* card) const {
  for(size_t i=0;i<cards_.size();++i) if(cards_[i].card==card) return i;
  return std::nullopt;
 }
 // The card can be moved: the row can be saved by this window, there is another place to take, and its Space is not on its way to another Profile.
 bool CanMove(const CardSlot& slot) const {
  return SpaceCardHandleEnabled({.cards=cards_.size(),.order_writable=SpaceRowOrderWritable(),
   .window_can_save=window_ && window_->GetType()==BrowserWindowInterface::TYPE_NORMAL && !window_->GetProfile()->IsOffTheRecord(),
   .moving=SpaceMovesNow(SpaceRowProfileName(slot.entry.profile),slot.entry.space)});
 }
 // The card at place `from` of the board goes to place `to`: saved through the Space bar's drop (the Profile's and the registry's rules are its), and
 // the page rebuilt once that is done (it also is when the preference changes; this one covers a drop that wrote nothing).
 void Save(size_t from,size_t to) {
  const auto items=[](const std::vector<SpaceRowEntry>& entries) {
   std::vector<SpaceRowItem> out;
   for(const auto& entry:entries) out.push_back({SpaceRowProfileName(entry.profile),entry.space});
   return out;
  };
  std::vector<SpaceRowEntry> shown;
  for(const auto& slot:cards_) shown.push_back(slot.entry);
  const auto move=SpaceCardRowIndices(items(row_),items(shown),from,to);
  if(move && from!=to) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce(&SaveSpaceRowOrder,window_,row_,move->from,move->to));
  Queue();
 }
 // Lifts the card of place `index`, pressed at `press` (screen): every card is on a layer already; the lifted one goes on top, over a shadow. The layout
 // keeps the places; the layers' transforms show the shuffle.
 bool Lift(size_t index,const gfx::Point& press) {
  if(!window_ || !GetWidget() || !CanMove(cards_[index])) return false;
  CardDrag drag;
  drag.from=drag.to=index;
  for(size_t i=0;i<cards_.size();++i) {
   views::View* card=cards_[i].card;
   if(!card->layer()) return false;
   drag.slots.push_back(SpaceDragMirror(card->bounds(),strip_->width(),base::i18n::IsRTL()));
   drag.places.push_back(card->bounds());
   drag.aimed.push_back(i);
  }
  gfx::Point at=press;
  views::View::ConvertPointFromScreen(strip_,&at);
  drag.grab=at.x()-drag.slots[index].x();
  auto shadow=std::make_unique<SpaceCardShadow>();
  gfx::Rect shade=cards_[index].card->bounds();
  shade.Inset(-SpaceCardShadow::kBlur);
  shadow->SetBoundsRect(shade);
  shadow_=strip_->AddChildView(std::move(shadow));
  ui::Layer* lifted=cards_[index].card->layer();
  lifted->parent()->StackAtTop(lifted);
  lifted->parent()->StackBelow(shadow_->layer(),lifted);
  drag_=std::move(drag);
  keys_=views::EventMonitor::CreateWindowMonitor(this,GetWidget()->GetNativeWindow(),{ui::EventType::kKeyPressed});
  return true;
 }
 // The pointer is at `point` (screen): the dragged card goes with it, the others make room, and off the board they all go back.
 void Follow(const gfx::Point& point) {
  drag_->last=point;
  // Only what shows of the board.
  gfx::Rect board=scroller_->GetVisibleBounds();
  views::View::ConvertRectToScreen(scroller_,&board);
  const bool inside=SpaceDragInRow(board,point);
  gfx::Point here=point;
  views::View::ConvertPointFromScreen(strip_,&here);
  int left=drag_->slots[drag_->from].x();
  size_t to=drag_->from;
  if(inside) {
   left=SpaceDragLeft(drag_->slots,here.x(),drag_->grab);
   to=SpaceDragPlace(drag_->slots,left);
  }
  if(to!=drag_->to) {
   drag_->to=to;
   if(window_) PlayInteractionFeedback(window_->GetProfile(),/*reorder=*/true);
  }
  Arrange(left);
  if(GetWidget()) GetWidget()->SetCursor(ui::Cursor(ui::mojom::CursorType::kGrabbing));
  scroll_step_=inside?SpaceDragScrollStep(board,point.x()):0;
  if(base::i18n::IsRTL()) scroll_step_=-scroll_step_;
  if(!scroll_step_) scroll_timer_.Stop();
  else if(!scroll_timer_.IsRunning()) scroll_timer_.Start(FROM_HERE,base::Milliseconds(16),this,&SpacesPage::ScrollTick);
 }
 // The lifted card follows the pointer at once; the others slide to the place they have now, but only when it is not the one they were already going to.
 void Arrange(int dragged_left) {
  const bool still=gfx::Animation::PrefersReducedMotion();
  for(size_t i=0;i<cards_.size() && i<drag_->slots.size();++i) {
   ui::Layer* layer=cards_[i].card->layer();
   if(!layer) continue;
   if(i==drag_->from) {
    const int dx=dragged_left-drag_->slots[i].x();
    layer->SetTransform(SpaceDragLiftTransform(dx,gfx::SizeF(layer->size()),kCardLiftScale));
    if(shadow_ && shadow_->layer()) shadow_->layer()->SetTransform(SpaceDragLiftTransform(dx,gfx::SizeF(shadow_->layer()->size()),kCardLiftScale));
    continue;
   }
   const size_t place=SpaceSlotWhileDragged(i,drag_->from,drag_->to);
   if(drag_->aimed[i]==place) continue;
   drag_->aimed[i]=place;
   gfx::Transform slide;
   slide.Translate(drag_->slots[place].x()-drag_->slots[i].x(),0);
   if(still) {
    layer->GetAnimator()->StopAnimating();
    layer->SetTransform(slide);
    continue;
   }
   ui::ScopedLayerAnimationSettings settings(layer->GetAnimator());
   settings.SetTransitionDuration(kCardSlide);
   settings.SetTweenType(gfx::Tween::EASE_OUT);
   layer->SetTransform(slide);
  }
 }
 void ScrollTick() {
  if(!drag_ || drag_->canceled || !scroller_->contents() || !scroll_step_) {scroll_timer_.Stop();return;}
  const gfx::PointF offset=scroller_->CurrentOffset();
  const float x=SpaceDragScrollTarget(offset.x(),scroll_step_,scroller_->contents()->width(),scroller_->GetVisibleRect().width());
  if(x==offset.x()) {scroll_timer_.Stop();return;}  // at the end, or the board fits
  scroller_->ScrollToOffset(gfx::PointF(x,offset.y()));
  Follow(drag_->last);
 }
 // The drag is over. A drop that moved the card settles it at its new place (the page is rebuilt in that order at once, below); any other end puts
 // every card back. The drop is saved once this event is over.
 void Finish(bool drop) {
  if(!drag_) return;
  const CardDrag drag=*std::exchange(drag_,std::nullopt);
  scroll_timer_.Stop();keys_.reset();
  const bool save=drop && !drag.canceled && drag.to!=drag.from;
  if(shadow_) strip_->RemoveChildViewT(std::exchange(shadow_,nullptr).get());
  const bool still=gfx::Animation::PrefersReducedMotion();
  for(size_t i=0;i<cards_.size() && i<drag.slots.size();++i) {
   ui::Layer* layer=cards_[i].card->layer();
   if(!layer) continue;
   gfx::Transform settled;
   if(save) settled.Translate(drag.slots[SpaceSlotWhileDragged(i,drag.from,drag.to)].x()-drag.slots[i].x(),0);
   if(still) {layer->GetAnimator()->StopAnimating();layer->SetTransform(settled);continue;}
   ui::ScopedLayerAnimationSettings settings(layer->GetAnimator());
   settings.SetTransitionDuration(kCardSlide);
   settings.SetTweenType(gfx::Tween::EASE_OUT);
   layer->SetTransform(settled);
  }
  if(save) Save(drag.from,drag.to);
 }
 void ApplyRestore() {
  if(!restore_ || !GetWidget()) return;
  GetWidget()->LayoutRootViewIfNecessary();
  const SpacesPageState state=*std::exchange(restore_,std::nullopt);
  const int reach=std::max(0,strip_->GetPreferredSize().width()-scroller_->width());
  scroller_->ScrollToOffset(gfx::PointF(std::clamp(state.scroll_x,0.f,float(reach)),0));
  for(const auto& [key,scroll]:scrolls_)
   if(const auto found=state.card_scroll.find(key);found!=state.card_scroll.end() && scroll->contents()) {
    // Within what the list holds now (its Space may have fewer rows than it had).
    const float down=float(std::max(0,scroll->contents()->height()-scroll->GetVisibleRect().height()));
    scroll->ScrollToOffset(gfx::PointF(0,std::clamp(found->second,0.f,down)));
   }
  for(const auto& [key,view]:tracked_) if(key==state.focus && view->GetWidget() && view->IsDrawn()) view->RequestFocus();
  for(const auto& slot:cards_) {
   const std::string prefix="row:"+slot.key+"/";
   if(auto* list=slot.card->row_list();list && state.focus.starts_with(prefix)) list->FocusRow(state.focus.substr(prefix.size()));
   if(const std::string tile="favorite:"+slot.key+"/";state.focus.starts_with(tile)) slot.card->favorites()->FocusTile(state.focus.substr(tile.size()));
  }
 }
 uint64_t tabs_epoch_=0;std::map<std::string,std::string> inputs_;
 std::map<raw_ptr<TabStripModel>,uint64_t> today_epochs_;  // by tab strip
 std::map<std::string,uint64_t> snooze_epochs_;             // by card: how many times its Space's snoozed pins were found changed (CheckSnoozed), or what its shut folders keep in view (Flush)
 std::set<int64_t> spoke_;                                  // the tabs (their handles) that said something since the last pass; `any_spoke_`: any may have
 bool any_spoke_=false;
 base::RepeatingTimer snooze_tick_;
 Window window_;std::unique_ptr<LibraryProfileObserver> profiles_;std::unique_ptr<SpacesTabFeed> feed_;bool queued_=false;DirtyKind dirty_=DirtyKind::kNone;
 raw_ptr<views::ScrollView> scroller_=nullptr;raw_ptr<views::View> strip_=nullptr,add_=nullptr;
 std::vector<std::pair<std::string,raw_ptr<views::View>>> tracked_;
 std::vector<std::pair<std::string,raw_ptr<views::ScrollView>>> scrolls_;
 std::set<std::string> folded_;
 int card_width_=kSpacesCardMax;
 std::optional<SpacesPageState> restore_;
 std::vector<SpaceRowEntry> row_;
 std::vector<CardSlot> cards_;
 std::optional<CardDrag> drag_;raw_ptr<SpaceCardShadow> shadow_=nullptr;
 std::optional<RowDrag> row_drag_;raw_ptr<SpaceRowGhost> ghost_=nullptr;raw_ptr<BoardDropMark> mark_=nullptr;base::RepeatingTimer row_scroll_timer_;
 bool pressed_=false,spent_=false,rebuild_owed_=false;int scroll_step_=0;
 base::ScopedObservation<views::Widget,views::WidgetObserver> active_window_{this};
 base::RepeatingTimer scroll_timer_;std::unique_ptr<views::EventMonitor> keys_;
 base::WeakPtrFactory<SpacesPage> weak_{this};
};
BEGIN_METADATA(SpacesPage)
END_METADATA
// The drag handle at the foot of a Space's card (the move cross): a press and drag lifts the card and moves it along the board, the Left and
// Right arrows move it one place. Both are saved as a drag of the Space's icon in the Space bar is (SpacesPage::Save). A click does nothing.
class SpaceCardHandle : public LibraryTextButton {
 METADATA_HEADER(SpaceCardHandle,LibraryTextButton)
 public:
 SpaceCardHandle(SpacesPage* page,SpaceCard* card,const std::u16string& name):LibraryTextButton(base::RepeatingClosure(),u""),page_(page),card_(card) {
  SetBorder(views::CreateEmptyBorder(gfx::Insets(1)));
  SetPreferredSize(gfx::Size(28,28));SetMinSize(gfx::Size(28,28));
  SetImageModel(STATE_NORMAL,ui::ImageModel::FromVectorIcon(kMoveCrossIcon,kColorToolbarButtonIcon,16));
  SetImageModel(STATE_DISABLED,ui::ImageModel::FromVectorIcon(kMoveCrossIcon,kColorToolbarButtonIconDisabled,16));
  SetFocusBehavior(FocusBehavior::ALWAYS);
  GetViewAccessibility().SetName(u"Move "+name);
  SetTooltipText(u"Drag to move "+name+u" (or press the Left and Right arrow keys)");
 }
 ui::Cursor GetCursor(const ui::MouseEvent&) override {
  return GetEnabled()?ui::Cursor(page_->Dragging()?ui::mojom::CursorType::kGrabbing:ui::mojom::CursorType::kGrab):ui::Cursor();
 }
 bool OnKeyPressed(const ui::KeyEvent& event) override {
  const bool left=event.key_code()==ui::VKEY_LEFT,right=event.key_code()==ui::VKEY_RIGHT;
  if(GetEnabled() && (left || right) && !(event.flags()&(ui::EF_SHIFT_DOWN|ui::EF_CONTROL_DOWN|ui::EF_ALT_DOWN|ui::EF_COMMAND_DOWN))) {
   page_->MoveByKey(card_,right);
   return true;
  }
  return LibraryTextButton::OnKeyPressed(event);
 }
 bool OnMousePressed(const ui::MouseEvent& event) override {
  press_=GetEnabled() && event.IsOnlyLeftMouseButton()?std::optional(event.location()):std::nullopt;
  if(press_) page_->Press(); else page_->EndPress();
  return LibraryTextButton::OnMousePressed(event);
 }
 bool OnMouseDragged(const ui::MouseEvent& event) override {
  if(press_ && page_->Drag(card_,this,*press_,event)) return true;
  return LibraryTextButton::OnMouseDragged(event);
 }
 void OnMouseReleased(const ui::MouseEvent& event) override {
  const bool pressed=press_.has_value();
  press_.reset();
  if(pressed && page_->Release(this,event)) {SetState(STATE_NORMAL);return;}
  LibraryTextButton::OnMouseReleased(event);
 }
 void OnMouseCaptureLost() override {
  press_.reset();
  page_->EndPress();
  LibraryTextButton::OnMouseCaptureLost();
 }
 private:
 raw_ptr<SpacesPage> page_;raw_ptr<const SpaceCard> card_;
 std::optional<gfx::Point> press_;
};
BEGIN_METADATA(SpaceCardHandle)
END_METADATA
// The Profile chip on a card's header: a small pill with the Profile's emoji and short name; it opens the list of Profiles (the Space menu's Set Profile).
class SpaceProfileChip : public views::LabelButton {
 METADATA_HEADER(SpaceProfileChip,views::LabelButton)
 public:
 SpaceProfileChip(PressedCallback callback,const std::u16string& text,const ThemeTokens& tokens):views::LabelButton(std::move(callback),text),tokens_(tokens) {
  SetTextSubpixelRenderingEnabled(false);
  SetEnabledTextColors(SkColor(tokens.text));SetTextColor(views::Button::STATE_DISABLED,SkColorSetA(tokens.text,120));
  SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(2,9)));
  SetMinSize(gfx::Size(0,24));
  label()->SetElideBehavior(gfx::ELIDE_TAIL);
  SetFocusBehavior(FocusBehavior::ALWAYS);
  SetHorizontalAlignment(gfx::ALIGN_CENTER);
  UpdateLook();
 }
 void SetTokens(const ThemeTokens& tokens) {
  tokens_=tokens;
  SetEnabledTextColors(SkColor(tokens.text));SetTextColor(views::Button::STATE_DISABLED,SkColorSetA(tokens.text,120));
  UpdateLook();
 }
 protected:
 void StateChanged(ButtonState old_state) override { views::LabelButton::StateChanged(old_state);UpdateLook(); }
 private:
 void UpdateLook() {
  const bool hot=GetState()==STATE_HOVERED || GetState()==STATE_PRESSED;
  SetBackground(views::CreateRoundedRectBackground(SkColorSetA(tokens_.text,hot?44:24),12));
 }
 ThemeTokens tokens_;
};
BEGIN_METADATA(SpaceProfileChip)
END_METADATA
// A row of a card's list is a SidebarRowView (sidebar_row_list.h): a pin, a folder or an imported pin not made yet, drawn as the sidebar draws its rows (a 16 pt icon, the title,
// the sidebar's row height, the hover shape, a folder's glyph shut or open), in the card's own look. A pin has the sidebar's own button at its end while the pointer is on it
// ("-" closes its page and keeps the pin, "x" removes an unloaded one: PressPinRowButton). A press and drag lifts the row (SpacesPage::DragRow); a click does what the card's
// activate callback says.
void SpaceCard::SetTokens(const ThemeTokens& tokens) {
 tokens_=tokens;
 for(const auto& restyle:restyle_) restyle.Run(tokens_);
 if(rows_) rows_->SetTokens(tokens_);
 SchedulePaint();
}
// ---- A row of a card dragged: within its card, to another Space of its Profile, or to a Space of another Profile.
bool SpacesPage::DragRow(views::View* view,SpaceCard* card,const gfx::Point& press,const ui::MouseEvent& event) {
 if(spent_) return true;
 if(drag_) return false;  // a card is on its way
 if(!row_drag_) {
  if(!event.IsOnlyLeftMouseButton() || !views::View::ExceededDragThreshold(event.location()-press)) return false;
  if(!LiftRow(view,card,ScreenPoint(view,press))) return false;
 }
 if(!row_drag_->canceled) FollowRow(ScreenPoint(view,event.location()));
 return true;
}
bool SpacesPage::ReleaseRow(views::View* view,const ui::MouseEvent& event) {
 const bool spent=spent_ || row_drag_;
 if(row_drag_) {
  if(!row_drag_->canceled) FollowRow(ScreenPoint(view,event.location()));
  FinishRow(/*drop=*/true);
 }
 EndPress();
 return spent;
}
// Whether `window` shows the Space of this card: only there can several be selected, and only there does a drag take the selection along. (A selection is the window's, of the tabs that show in it: a
// Favorite is on the card of every Space, the pins that are selected with it are not.)
bool WindowShowsSpace(BrowserWindowInterface* window,const std::string& space) { return window && ActiveSpace(window)==space; }
// The tabs of a card in the order it shows them (a folder a rule sorts is not in the strip's): the order a range is selected in, and the one a selection keeps where it is dropped.
std::vector<tabs::TabInterface*> TabsAsShown(SpaceCard* card) {
 std::vector<tabs::TabInterface*> shown;
 for(const auto& favorite:card->favorites()->favorites()) if(favorite.tab) shown.push_back(favorite.tab.get());
 if(auto* list=card->row_list())
  for(const auto& at:list->ShownRows()) if(const auto& listed=list->rows()[at.index];listed.tab && listed.kind!=SpaceOutlineRow::Kind::kSnoozed) shown.push_back(listed.tab.get());
 return shown;
}
// What a drag of `row` takes along: the row alone, or, when its tab is one of several that are selected in its window, all of them (a split view as one row), in the order the card shows them (those it does not show after them).
std::vector<SpaceOutlineRow> SpacesPage::DraggedWith(const CardSlot& slot,const SpaceOutlineRow& row) const {
 std::vector<SpaceOutlineRow> out;
 std::set<tabs::TabInterface*> taken;
 tabs::TabInterface* lifted=row.tab.get();
 if(lifted && WindowShowsSpace(slot.window.get(),slot.entry.space) && lifted->IsSelected() && row.kind!=SpaceOutlineRow::Kind::kSnoozed)
  for(tabs::TabInterface* tab:*slot.window->GetTabStripModel()) {
   if(!tab->IsSelected()) continue;
   if(const auto panes=SpaceRowPanes(tab);tab->IsSplit() && !panes.empty()) tab=panes.front().tab.get();
   if(!taken.insert(tab).second) continue;
   SpaceOutlineRow other;
   other.tab=tab->GetWeakPtr();other.split=tab->IsSplit();
   const bool pinned=tab->IsPinned(),favorite=pinned && IsFavorite(tab->GetContents());
   other.kind=favorite?SpaceOutlineRow::Kind::kFavorite:pinned?SpaceOutlineRow::Kind::kPin:SpaceOutlineRow::Kind::kToday;
   other.id=pinned?TabArchiveIdentity(tab->GetContents()):"h"+base::NumberToString(tab->GetHandle().raw_value());
   other.list=pinned && !favorite?TabFolder(tab->GetContents()):std::string();
   out.push_back(std::move(other));
  }
 if(out.size()<2) return {row};
 std::map<tabs::TabInterface*,size_t> rank;
 for(tabs::TabInterface* tab:TabsAsShown(slot.card)) rank.emplace(tab,rank.size());
 std::ranges::stable_sort(out,{},[&](const SpaceOutlineRow& other){const auto at=rank.find(other.tab.get());return at==rank.end()?rank.size():at->second;});
 return out;
}
// Lifts the row or tile pressed at `press` (screen): it stays in its place, faded, and a copy of it follows the pointer.
bool SpacesPage::LiftRow(views::View* view,SpaceCard* card,const gfx::Point& press) {
 auto* button=views::AsViewClass<SidebarRowView>(view);
 auto* tile=views::AsViewClass<CardFavoriteTile>(view);
 const auto index=IndexOf(card);
 if(!window_ || !GetWidget() || (!button && !tile) || !index || !cards_[*index].window) return false;
 const SpaceOutlineRow row=button?button->row():tile->favorite();
 switch(row.kind) {
  case SpaceOutlineRow::Kind::kPending:
  case SpaceOutlineRow::Kind::kDivider:
  case SpaceOutlineRow::Kind::kNewTab:
  case SpaceOutlineRow::Kind::kSnoozeHeader:
   return false;
  default:
   break;
 }
 RowDrag drag;
 drag.from=*index;
 drag.row=row;
 drag.rows=DraggedWith(cards_[*index],row);
 for(const auto& dragged:drag.rows) {
  if(dragged.kind==SpaceOutlineRow::Kind::kFavorite) drag.favorites.insert(dragged.id);
  drag.ids.emplace(dragged.kind==SpaceOutlineRow::Kind::kToday,dragged.id);
  drag.not_carried=drag.not_carried || (dragged.tab && !PageCanChangeProfile(dragged.tab.get()));
 }
 drag.grab=press-view->GetBoundsInScreen().OffsetFromOrigin();
 drag.last=press;
 drag.source=std::make_unique<views::ViewTracker>(view);
 if(auto* manager=g_browser_process->profile_manager())
  if(Profile* profile=manager->GetProfileByPath(cards_[*index].entry.profile))
   for(const auto& dragged:drag.rows)
    drag.holds_snapshot=drag.holds_snapshot || SnapshotsInRow(profile,dragged.kind==SpaceOutlineRow::Kind::kFolder,dragged.id,dragged.tab.get())>0;
 // (several tabs: how many; which they are is still to be seen in their places)
 const std::u16string title=drag.rows.size()>1?base::NumberToString16(drag.rows.size())+u" tabs":row.title;
 ghost_=strip_->AddChildView(std::make_unique<SpaceRowGhost>(button?button->IconModel():tile->IconModel(),title,card->tokens()));
 // A row that is lifted stays built (its card's list recycles the rows that scroll out of sight).
 if(auto* list=card->row_list();list && button) list->HoldRow(button->key());
 mark_=strip_->AddChildView(std::make_unique<BoardDropMark>());
 // The row stays in its place, faded, until the drop. A Favorite is faded on every card of its Profile: it is one tile, shown on each.
 if(button) {
  drag.made_layer=!view->layer();
  if(drag.made_layer) view->SetPaintToLayer();
  view->layer()->SetFillsBoundsOpaquely(false);
  view->layer()->SetOpacity(0.35f);
 }
 for(const auto& slot:cards_) slot.card->favorites()->SetLifted(drag.favorites);
 row_drag_=std::move(drag);
 keys_=views::EventMonitor::CreateWindowMonitor(this,GetWidget()->GetNativeWindow(),{ui::EventType::kKeyPressed});
 // (the ghost's reason, once there is one, is set by ShowRowTarget)
 ghost_->SetSize(ghost_->GetPreferredSize());
 return true;
}
void SpacesPage::MoveGhost() {
 if(!row_drag_ || !ghost_) return;
 gfx::Point at=row_drag_->last;
 views::View::ConvertPointFromScreen(strip_,&at);
 const auto& tile=ghost_->tile();
 ghost_->SetSize(tile?*tile:gfx::Size(std::min(260,std::max(160,ghost_->GetPreferredSize().width())),ghost_->GetPreferredSize().height()));
 // (held where it was pressed; a tile, or the copy of a tile, by its middle)
 const bool from_tile=row_drag_->row.kind==SpaceOutlineRow::Kind::kFavorite;
 const gfx::Vector2d held=tile || from_tile?gfx::Vector2d(tile?ghost_->width()/2:24,ghost_->height()/2):row_drag_->grab.OffsetFromOrigin();
 const int x=std::clamp(at.x()-held.x(),0,std::max(0,strip_->width()-ghost_->width()));
 const int y=std::clamp(at.y()-held.y(),0,std::max(0,strip_->height()-ghost_->height()));
 // (`at` is where it shows; a right-to-left board lays its views out mirrored, as the card drag's places are.)
 ghost_->SetPosition(SpaceDragMirror(gfx::Rect(gfx::Point(x,y),ghost_->size()),strip_->width(),base::i18n::IsRTL()).origin());
 strip_->ReorderChildView(ghost_,strip_->children().size());
}
// The pointer is at `point` (screen): the copy goes with it, the place it would land shows, and a card's list or the board scrolls near an edge.
void SpacesPage::FollowRow(const gfx::Point& point) {
 if(!row_drag_) return;
 row_drag_->last=point;
 row_drag_->target=ResolveRowTarget(point);
 ShowRowTarget();
 MoveGhost();
 // The board scrolls sideways near its edges; the list of the card under the pointer, up and down near its top and bottom.
 gfx::Rect board=scroller_->GetVisibleBounds();
 views::View::ConvertRectToScreen(scroller_,&board);
 const bool inside=SpaceDragInRow(board,point);
 row_drag_->step_x=inside?SpaceDragScrollStep(board,point.x()):0;
 if(base::i18n::IsRTL()) row_drag_->step_x=-row_drag_->step_x;
 row_drag_->step_y=0;
 for(size_t i=0;inside && i<cards_.size();++i) {
  views::ScrollView* list=cards_[i].card->list();
  if(!list) continue;
  gfx::Rect box=list->GetBoundsInScreen();
  if(point.x()<box.x() || point.x()>=box.right()) continue;
  // (over Favorites that do not all fit, theirs)
  const views::ScrollView* grid=views::ScrollView::GetScrollViewForContents(cards_[i].card->favorites());
  row_drag_->scroll_grid=grid && grid->contents()->height()>grid->GetVisibleRect().height() && grid->GetBoundsInScreen().Contains(point);
  if(row_drag_->scroll_grid) box=grid->GetBoundsInScreen();
  row_drag_->step_y=BoardListScrollStep(box.y(),box.bottom(),point.y());
  row_drag_->scroll_card=i;
  break;
 }
 if(!row_drag_->step_x && !row_drag_->step_y) row_scroll_timer_.Stop();
 else if(!row_scroll_timer_.IsRunning()) row_scroll_timer_.Start(FROM_HERE,base::Milliseconds(16),this,&SpacesPage::RowScrollTick);
}
void SpacesPage::RowScrollTick() {
 if(!row_drag_ || row_drag_->canceled || (!row_drag_->step_x && !row_drag_->step_y)) {row_scroll_timer_.Stop();return;}
 bool moved=false;
 if(row_drag_->step_x && scroller_->contents()) {
  const gfx::PointF offset=scroller_->CurrentOffset();
  const float x=SpaceDragScrollTarget(offset.x(),row_drag_->step_x,scroller_->contents()->width(),scroller_->GetVisibleRect().width());
  if(x!=offset.x()) {scroller_->ScrollToOffset(gfx::PointF(x,offset.y()));moved=true;}
 }
 if(row_drag_->step_y && row_drag_->scroll_card<cards_.size()) {
  SpaceCard* card=cards_[row_drag_->scroll_card].card;
  if(views::ScrollView* list=row_drag_->scroll_grid?views::ScrollView::GetScrollViewForContents(card->favorites()):card->list();list && list->contents()) {
   const gfx::Point before=list->GetVisibleRect().origin();
   const float end=float(std::max(0,list->contents()->height()-list->GetVisibleRect().height()));
   list->ScrollToOffset(gfx::PointF(0,std::clamp(list->CurrentOffset().y()+float(row_drag_->step_y),0.f,end)));
   moved=moved || list->GetVisibleRect().origin()!=before;
  }
 }
 if(!moved) return;
 FollowRow(row_drag_->last);
}
// What the pointer is over: a place in a card's list, as the sidebar resolves its own (ResolveRowDrop and RowDropPlace for the pinned rows; InsertionSlotAt and InsertionLineFor for Today's), and
// whether the row may go there. A card's list is the pinned rows, the Snoozed section, the divider and Today's rows: the pointer's section is spaces_today_policy.h's CardZoneAt (a snoozed row is
// dragged out like a pin; nothing is dropped into the Snoozed section).
BoardDropFacts SpacesPage::DropFacts(size_t index) {
 const CardSlot& from=cards_[row_drag_->from];
 const CardSlot& to=cards_[index];
 BoardDropFacts facts;
 facts.folder=row_drag_->row.kind==SpaceOutlineRow::Kind::kFolder;
 facts.reach=index==row_drag_->from?BoardReach::kSameSpace:(from.entry.profile==to.entry.profile?BoardReach::kOtherSpace:BoardReach::kOtherProfile);
 facts.holds_snapshot=row_drag_->holds_snapshot;
 facts.not_carried=row_drag_->not_carried;
 facts.target_window=!!to.window;
 auto writable=row_drag_->writable.find(to.entry.profile);
 if(writable==row_drag_->writable.end()) {
  auto* manager=g_browser_process->profile_manager();
  Profile* profile=manager?manager->GetProfileByPath(to.entry.profile):nullptr;
  writable=row_drag_->writable.emplace(to.entry.profile,profile && HasWritableSidebarFolders(profile->GetPrefs()) && HasWritableWorkspaceRegistry(profile->GetPrefs())).first;
 }
 facts.target_unwritable=!writable->second;
 return facts;
}
std::u16string SpacesPage::DropRefusal(BoardDropFacts facts,const std::string& list,bool ruled) const {
 // Each of what is dragged has to be able to go there: they go together or not at all.
 for(const SpaceOutlineRow& each:row_drag_->rows) {
  facts.split=!facts.folder && each.split;
  facts.from_today=each.kind==SpaceOutlineRow::Kind::kToday;
  facts.grouped=facts.from_today && each.tab && each.tab->GetGroup().has_value();
  facts.rule_blocks=ruled && list==each.list && each.kind!=SpaceOutlineRow::Kind::kFavorite;
  if(const std::u16string refusal=BoardDropRefusal(facts);!refusal.empty()) return refusal;
 }
 return std::u16string();
}
SpacesPage::BoardTarget SpacesPage::ResolveRowTarget(const gfx::Point& point) {
 BoardTarget out;
 if(!row_drag_) return out;
 const std::vector<SpaceOutlineRow>& dragged_rows=row_drag_->rows;
 const auto is_dragged=[&](const SpaceOutlineRow& row){return row_drag_->ids.contains({row.kind==SpaceOutlineRow::Kind::kToday,row.id});};
 // A Favorites area follows the pointer in and out by the sidebar's rules: it settles its size once, and opens the slot; none where the drop would be refused. (Every one it has been over hears that it left.)
 for(size_t i=0;i<cards_.size();++i) {
  CardFavorites* grid=cards_[i].card->favorites();
  if(!grid->following() && !cards_[i].card->GetBoundsInScreen().Contains(point)) continue;
  BoardDropFacts facts=DropFacts(i);
  facts.to_favorites=true;
  if(grid->FollowDrag(point,DropRefusal(facts,std::string(),/*ruled=*/false).empty()?int(dragged_rows.size()):0,row_drag_->favorites)) cards_[i].card->DeprecatedLayoutImmediately();
 }
 gfx::Rect visible=scroller_->GetVisibleBounds();
 views::View::ConvertRectToScreen(scroller_,&visible);
 if(!visible.Contains(point)) return out;
 auto* manager=g_browser_process->profile_manager();
 for(size_t i=0;i<cards_.size();++i) {
  SpaceCard* card=cards_[i].card;
  if(!card->GetBoundsInScreen().Contains(point)) continue;
  CardFavorites* grid=card->favorites();
  views::ScrollView* list=card->list();
  if(!list) return out;
  gfx::Rect area=list->GetBoundsInScreen();
  area.Intersect(visible);
  const auto slot=grid->DropSlot();
  // (what cannot go there opens no slot: over the area as it is, it is told why)
  out.favorites=slot.has_value() || grid->ContainsScreenPoint(point);
  // Over the Space's title it is the top of what the list shows, as in the sidebar.
  const gfx::Point at_row(point.x(),std::max(point.y(),area.y()));
  if(!out.favorites && !area.Contains(at_row)) return out;
  // The rows as shown (a folder shut hides what is in it), top to bottom: where each is comes from the list's geometry, not from views (most rows have none).
  SidebarRowList* row_list=card->row_list();
  if(!row_list) return out;
  const SpaceOutlineRow& dragged=row_drag_->row;
  const bool same_card=i==row_drag_->from;
  std::vector<SidebarRow> rows;           // the pinned rows
  std::vector<base::WeakPtr<tabs::TabInterface>> pages;  // the page of each (none: a folder, or a pin that is no tab yet)
  std::vector<gfx::Rect> blocks;
  std::vector<gfx::Rect> today_rects;     // Today's rows that stay (the dragged one is not among them)
  std::vector<base::WeakPtr<tabs::TabInterface>> today_tabs;
  std::optional<gfx::Rect> divider;
  std::optional<gfx::Rect> new_tab;       // Today's first row, which takes no drop itself: over it is the top of Today
  std::optional<gfx::Rect> snoozed;       // the Snoozed section: its header and the rows under it (just the header while it is folded)
  std::optional<size_t> own_place;        // the dragged Today row's place among the others: how many of them are above it
  // (over the Favorites the rows do not matter)
  if(!out.favorites) for(const auto& shown:row_list->ShownRows()) {
   const SpaceOutlineRow& listed=row_list->rows()[shown.index];
   if(listed.kind==SpaceOutlineRow::Kind::kDivider) {divider=shown.screen;continue;}
   if(listed.kind==SpaceOutlineRow::Kind::kNewTab) {new_tab=shown.screen;continue;}
   if(listed.kind==SpaceOutlineRow::Kind::kSnoozeHeader || listed.kind==SpaceOutlineRow::Kind::kSnoozed) {
    if(snoozed) snoozed->Union(shown.screen); else snoozed=shown.screen;
    continue;
   }
   if(listed.kind==SpaceOutlineRow::Kind::kToday) {
    if(is_dragged(listed)) {if(dragged_rows.size()==1) own_place=today_rects.size();continue;}
    today_rects.push_back(shown.screen);today_tabs.push_back(listed.tab);
    continue;
   }
   SidebarRow row;
   row.rect=shown.screen;
   row.folder=listed.kind==SpaceOutlineRow::Kind::kFolder;
   row.expanded=row.folder && row_list->IsOpen(listed.id);
   row.id=listed.id;row.list=listed.list;row.depth=int(listed.depth);
   rows.push_back(std::move(row));
   pages.push_back(listed.kind==SpaceOutlineRow::Kind::kPin?listed.tab:base::WeakPtr<tabs::TabInterface>());
  }
  for(size_t r=0;r<rows.size();++r) {
   gfx::Rect block=rows[r].rect;
   // A folder's block is its row and every row below it that is deeper (what is in it).
   for(size_t next=r+1;rows[r].folder && next<rows.size() && rows[next].depth>rows[r].depth;++next) block.Union(rows[next].rect);
   blocks.push_back(block);
  }
  RowDrop drop;
  // A page on its own joins the page's row it is dropped on the middle of, in a split view, by the sidebar's own rules (sidebar_row_drop.h, RowJoinFor); its quarters place it above or below. Onto a
  // card of another Profile there is no join: the page is made anew there, and may have to ask first (StartRowMove).
  const bool joins=dragged_rows.size()==1 && dragged.tab && !dragged.split && dragged.kind!=SpaceOutlineRow::Kind::kFolder && DropFacts(i).reach!=BoardReach::kOtherProfile;
  const auto join_of=[&](const base::WeakPtr<tabs::TabInterface>& page) {return joins && page?RowJoinFor({dragged.tab.get()},page.get(),cards_[i].entry.space):RowJoin::kNo;};
  const auto join_row=[&](const base::WeakPtr<tabs::TabInterface>& page,const gfx::Rect& row,RowJoin answer) {
   out.valid=true;out.card=i;out.join=page;out.join_row=out.join_shown=row;out.join_shown.Intersect(area);
   out.full=answer==RowJoin::kFull;
  };
  const CardZone zone=CardZoneAt(snoozed,divider,at_row.y());
  if(out.favorites) {
   out.valid=true;out.card=i;
   out.slot=slot.value_or(0);out.tile=grid->DropTile();
  } else if(zone==CardZone::kSnoozed) {
   // Nothing goes into the Snoozed section: no line, and the copy says why; the release does nothing.
   BoardDropFacts refused;
   refused.to_snoozed=true;
   out.valid=true;out.card=i;
   out.refusal=BoardDropRefusal(refused);
   return out;
  } else if(zone==CardZone::kPinned) {
   // What the row under the pointer says to a join.
   for(size_t r=0;joins && r<rows.size();++r) if(at_row.y()>=rows[r].rect.y() && at_row.y()<rows[r].rect.bottom()) rows[r].join=join_of(pages[r]);
   drop=ResolveRowDrop(rows,at_row,area);
   if(drop.kind==RowDropKind::kNone) return out;
   // Over its own row: it stays where it is.
   if(drop.kind!=RowDropKind::kEnd && same_card && row_drag_->ids.contains({false,rows[drop.row].id})) return out;
   if(drop.kind==RowDropKind::kJoin || drop.kind==RowDropKind::kFull) join_row(pages[drop.row],rows[drop.row].rect,rows[drop.row].join);
   auto place=RowDropPlace(rows,drop);
   if(!place && !out.join) return out;
   // Worked out without the dragged rows: one of them is no neighbour, and a drop back where they were is none (row_block.h).
   if(place && same_card) {
    std::vector<std::string> in_list,block;
    for(const SidebarRow& row:rows) if(row.list==place->list) in_list.push_back(row.id);
    for(const auto& other:dragged_rows) block.push_back(other.id);
    const auto at=PlaceForBlock(in_list,block,place->before,place->first);
    if(!at) return out;
    place->before=at->before;place->first=at->first;
   }
   if(place) {out.valid=true;out.card=i;out.list=place->list;out.before=place->before;out.first=place->first;}
  } else {
   // Today: before the first row whose middle is below the pointer, else after the last (what the sidebar's Today does), and the line where it would land.
   // On a row the page can join, its middle joins it.
   TodaySlot at=TodaySlotAt(today_rects,at_row.y());
   const TodayDrop today=TodayDropAt(at.sorted,at_row.y(),[&](size_t r){return join_of(today_tabs[at.order[r]]);});
   at.slot=today.slot;
   if(today.join) join_row(today_tabs[at.order[*today.join]],at.sorted[*today.join],join_of(today_tabs[at.order[*today.join]]));
   else {
    // Just where it is: its own place among the others.
    if(own_place && TodaySlotIsOwnPlace(at.slot,*own_place)) return out;
    const TodayNeighbours neighbours=TodayNeighboursOf(at);
    out.valid=true;out.card=i;out.today=true;
    if(neighbours.before) out.today_before=today_tabs[*neighbours.before];
    if(neighbours.after) out.today_after=today_tabs[*neighbours.after];
    gfx::Rect line=TodayInsertionLine(at.sorted,at.slot,new_tab.value_or(*divider));
    line.Intersect(area);
    out.line=line;
   }
  }
  const CardSlot& from=cards_[row_drag_->from];
  const CardSlot& to=cards_[i];
  // What the person is told when it cannot go there.
  BoardDropFacts facts=DropFacts(i);
  facts.to_today=out.today;
  facts.to_favorites=out.favorites;
  out.reach=facts.reach;
  Profile* source_profile=manager?manager->GetProfileByPath(from.entry.profile):nullptr;
  Profile* target_profile=manager?manager->GetProfileByPath(to.entry.profile):nullptr;
  if(!source_profile || !target_profile) {out.valid=false;return out;}
  if(out.join) {
   // (the page takes the row's section: none of the rules about sections, folders and sorted lists is about it)
   if(facts.target_unwritable) {out.refusal=BoardDropRefusal(facts);out.join.reset();}
   else if(out.full) out.refusal=u"Split is full";
   return out;
  }
  if(facts.folder && !out.today && !out.favorites) {
   auto fit=row_drag_->fits.find({i,out.list});
   if(fit==row_drag_->fits.end()) {
    std::vector<BoardRowRef> refs;
    std::map<std::string,std::string> parents;
    if(auto* from_list=cards_[row_drag_->from].card->row_list())
     for(const auto& listed:from_list->rows()) {
      if(listed.kind!=SpaceOutlineRow::Kind::kFolder && listed.kind!=SpaceOutlineRow::Kind::kPin && listed.kind!=SpaceOutlineRow::Kind::kPending) continue;
      refs.push_back({listed.id,listed.list,listed.kind==SpaceOutlineRow::Kind::kFolder,listed.split});
      if(listed.kind==SpaceOutlineRow::Kind::kFolder) parents[listed.id]=listed.list;
     }
    RowDrag::FolderFit found;
    found.holds_split=dragged.holds_split || FolderHoldsSplitRow(refs,dragged.id);
    found.into_itself=same_card && IsWithinFolder(parents,out.list,dragged.id);
    const auto& source_data=source_profile->GetPrefs()->GetDict(kSidebarFoldersPref);
    const auto& target_data=target_profile->GetPrefs()->GetDict(kSidebarFoldersPref);
    // Within its Space a folder is moved, not copied: only how deep it would nest counts (the copy's limit on the number of folders is for another Space).
    found.too_deep=!found.into_itself && (same_card?FolderDepth(target_data,out.list)+FolderSubtreeHeight(source_data,dragged.id)>kMaxSidebarFolderDepth
                                                  :!FolderSubtreeFitsUnder(source_data,dragged.id,out.list,target_data));
    fit=row_drag_->fits.emplace(std::pair(i,out.list),found).first;
   }
   facts.holds_split=fit->second.holds_split;facts.into_itself=fit->second.into_itself;facts.too_deep=fit->second.too_deep;
  }
  // A folder a sort rule orders: no new place by hand inside it (what lands there from elsewhere goes where the rule puts it).
  const auto* ruled_list=same_card && !out.list.empty()?row_list->FindFolder(out.list):nullptr;
  out.refusal=DropRefusal(facts,out.list,ruled_list && ruled_list->ruled);
  if(out.today || out.favorites) return out;
  // Where it would land, as the sidebar's drop shows it: a line between rows, or an outline round the folder it goes into.
  // The line is as wide as the row it stands for (sidebar_row_metrics.h): in a folder, as far in as the folder's rows.
  const auto line=[&](const gfx::Rect& row,int y,const SidebarRowShape& shape) {
   gfx::Rect rect(row.x()+(base::i18n::IsRTL()?0:shape.start),y-1,std::max(0,row.width()-shape.start),3);
   rect.Intersect(area);
   return rect;
  };
  const auto shape_of=[&](size_t row){return SidebarRowShapeFor(rows[row].folder,size_t(rows[row].depth));};
  switch(drop.kind) {
   case RowDropKind::kInto: {
    gfx::Rect block=blocks[drop.row];
    block.Intersect(area);
    out.outline=block;
    break;
   }
   case RowDropKind::kBefore:
    out.line=line(rows[drop.row].rect,rows[drop.row].rect.y()-1,shape_of(drop.row));
    break;
   case RowDropKind::kAfter:
    out.line=line(rows[drop.row].rect,blocks[drop.row].bottom()+1,shape_of(drop.row));
    break;
   case RowDropKind::kFirstIn:
    out.line=line(rows[drop.row].rect,rows[drop.row].rect.bottom()+1,SidebarRowShapeFor(/*folder=*/false,size_t(rows[drop.row].depth)+1));
    break;
   case RowDropKind::kEnd: {
    int bottom=area.y();
    for(const auto& block:blocks) bottom=std::max(bottom,block.bottom());
    out.line=gfx::Rect(area.x()+8,std::min(bottom+1,area.bottom()-3),std::max(0,area.width()-16-kFolderRowOverhang),3);
    break;
   }
   case RowDropKind::kNone:
   case RowDropKind::kJoin:  // (handled above)
   case RowDropKind::kFull:
    break;
  }
  // Into a folder a rule orders, from another list: it goes where the rule puts it, so the whole folder is outlined rather than a gap.
  if(out.refusal.empty() && !out.list.empty() && !out.outline)
   for(size_t r=0;r<rows.size();++r)
    if(rows[r].folder && rows[r].id==out.list) {
     if(const auto* ruled_folder=row_list->FindFolder(out.list);ruled_folder && ruled_folder->ruled) {
      gfx::Rect block=blocks[r];
      block.Intersect(area);
      out.line.reset();
      out.outline=block;
     }
     break;
    }
  return out;
 }
 return out;
}
void SpacesPage::ShowRowTarget() {
 if(!row_drag_ || !ghost_ || !mark_) return;
 BoardTarget& target=row_drag_->target;
 // Over the middle of a row it joins: the row as the drop would leave it, in the sidebar's own drawing (or that the split view there is full), and no copy under the pointer over it.
 tabs::TabInterface* joined=target.valid?target.join.get():nullptr;
 ghost_->layer()->SetOpacity(joined?0:1);
 if(joined) {
  mark_->Hide();
  tabs::TabInterface* before=ShowCardJoin(strip_,row_drag_->row.tab.get(),joined,target.join_row,target.join_shown,target.full,row_drag_->last,cards_[target.card].card->tokens());
  target.join_before=before?before->GetWeakPtr():base::WeakPtr<tabs::TabInterface>();
  return;
 }
 HideDropMark();
 ghost_->SetTile(target.valid && target.refusal.empty() && target.tile?std::optional<gfx::Size>(target.tile->size()):std::nullopt);
 if(ghost_->SetReason(target.valid?target.refusal:std::u16string())) ghost_->SetSize(gfx::Size(ghost_->width(),ghost_->GetPreferredSize().height()));
 if(!target.valid || !target.refusal.empty()) {
  mark_->Hide();
  return;
 }
 const SkColor color=SkColor(cards_[target.card].card->tokens().accent);
 const auto to_board=[&](gfx::Rect rect) {
  gfx::Point origin=rect.origin();
  views::View::ConvertPointFromScreen(strip_,&origin);
  rect.set_origin(origin);
  return SpaceDragMirror(rect,strip_->width(),base::i18n::IsRTL());
 };
 // (the Favorites show the place themselves: the slot they have opened)
 if(target.outline) {
  gfx::Rect outline=*target.outline;
  outline.Inset(gfx::Insets::VH(0,4));
  mark_->ShowOutline(to_board(outline),color);
 } else if(target.line) {
  mark_->ShowLine(to_board(gfx::Rect(target.line->x(),target.line->CenterPoint().y()-kDropLineHeight/2,target.line->width(),kDropLineHeight)),color);
 }
 else mark_->Hide();
}
namespace {
// The drop, once the release is over (the page is built again by it): which move it is, and what is said when it was not made.
struct RowMove {
 SpaceOutlineRow row;                // a folder, or
 std::vector<SpaceOutlineRow> rows;  // the tabs, in the strip's order (`row` alone, or a selection)
 base::FilePath from_profile,to_profile;
 std::string from_space,to_space;
 Window from_window,to_window;
 std::string list,before;bool first=false;
 bool to_favorites=false;int slot=0;  // it lands among the Favorites of the Space's Profile
 bool to_today=false;   // it lands in the Space's Today: before `today_before`, or after `today_after`
 base::WeakPtr<tabs::TabInterface> today_before,today_after;
 bool to_join=false;    // it joins the row of `join` in a split view, before the row's page `join_before` or last
 base::WeakPtr<tabs::TabInterface> join,join_before;
};
}  // namespace
void SpacesPage::FinishRow(bool drop) {
 if(!row_drag_) return;
 RowDrag drag=*std::exchange(row_drag_,std::nullopt);
 row_scroll_timer_.Stop();keys_.reset();
 if(drag.from<cards_.size()) if(auto* list=cards_[drag.from].card->row_list()) list->ReleaseHold();
 if(ghost_) strip_->RemoveChildViewT(std::exchange(ghost_,nullptr).get());
 if(mark_) strip_->RemoveChildViewT(std::exchange(mark_,nullptr).get());
 EndSidebarDrop();
 if(views::View* source=drag.source?drag.source->view():nullptr) {
  if(drag.made_layer) source->DestroyLayer();
  else if(source->layer()) source->layer()->SetOpacity(1);
 }
 const BoardTarget& target=drag.target;
 if(!drop || drag.canceled || !target.valid || !target.refusal.empty() || drag.from>=cards_.size() || target.card>=cards_.size()) {EndFavoritesDrag();return;}
 if(!target.favorites) EndFavoritesDrag();
 const CardSlot& from=cards_[drag.from];
 const CardSlot& to=cards_[target.card];
 RowMove move;
 move.row=drag.row;move.rows=drag.rows;
 move.from_profile=from.entry.profile;move.to_profile=to.entry.profile;
 move.from_space=from.entry.space;move.to_space=to.entry.space;
 move.from_window=from.window;move.to_window=to.window;
 move.list=target.list;move.before=target.before;move.first=target.first;
 move.to_favorites=target.favorites;move.slot=target.slot;
 move.to_today=target.today;move.today_before=target.today_before;move.today_after=target.today_after;
 move.to_join=!!target.join;move.join=target.join;move.join_before=target.join_before;
 // Once this event is over: the move changes the rows this release came from.
 base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpacesPage> self,Window shown,RowMove move) {
  const ScopedRowDrop dropping;  // a row moved by dragging its card does not glide in the sidebar (crescent/row_glide.h)
  const bool folder=move.row.kind==SpaceOutlineRow::Kind::kFolder;
  std::u16string note;
  // What was dragged is looked at again: a tab that closed or went to another window since stops the move.
  std::vector<base::WeakPtr<tabs::TabInterface>> dragged;
  // (what is dragged now: none of it is brought to the front while another of it moves)
  const auto together=[&dragged]{
   std::vector<tabs::TabInterface*> tabs;
   for(const auto& tab:dragged) if(tab) tabs.push_back(tab.get());
   return tabs;
  };
  if(!move.from_window) note=u"Open a window of this Profile first.";
  for(const auto& row:move.rows) {
   if(folder || !note.empty()) break;
   tabs::TabInterface* tab=row.tab.get();
   if(!tab || tab->GetBrowserWindowInterface()!=move.from_window.get() || move.from_window->GetTabStripModel()->GetIndexOfTab(tab)==TabStripModel::kNoTab) note=u"That tab is not there any more.";
   else dragged.push_back(tab->GetWeakPtr());
  }
  // (A snoozed row that is dragged out of its section wakes, and goes where the line showed as a pin does: the function that moves it wakes it, once nothing can refuse the move. In another Profile
  // the pin that is made has no reminder; the one here keeps it until it leaves.)
  bool some=false;  // (of several: one has moved)
  if(!note.empty()) {
   // (nothing is moved)
  } else if(move.to_join) {
   note=JoinTabToRowAt(move.from_window.get(),dragged.empty()?nullptr:dragged.front().get(),move.join.get(),move.join_before.get(),move.to_space);
  } else if(move.from_profile!=move.to_profile) {
   if(!move.to_window) {
    note=u"Open a window of that Profile first.";
   } else {
    TodayPlace into;
    into.today=move.to_today;into.before=move.today_before;into.after=move.today_after;
    into.favorites=move.to_favorites;into.slot=move.slot;
    note=MoveRowToOtherProfile(move.from_window.get(),folder,move.row.id,dragged,move.to_window.get(),move.to_space,move.list,move.before,move.first,shown,into);
   }
  } else if(folder) {
   // The same Space's rows as the sidebar's drop moves them, another Space's as Move to Space does.
   if(move.from_space==move.to_space) note=PlaceSpaceRow(move.from_window.get(),move.from_space,nullptr,move.row.id,move.row.list,move.list,move.before,move.first);
   else note=MoveFolderToSpaceAt(move.from_window.get(),move.row.id,move.to_space,move.list,move.before,move.first);
  } else {
   // One after another, so that they stand together at the place: each before the same neighbour, or after the one before it. (The Favorites take their place as one block.)
   base::WeakPtr<tabs::TabInterface> after=move.today_after;
   if(move.to_favorites) note=MoveTabsToFavoritesAt(move.from_window.get(),together(),move.slot);
   for(const size_t at:PlacementOrder(dragged.size(),move.first)) {
    tabs::TabInterface* tab=dragged[at].get();
    if(!tab || move.to_favorites) continue;
    const bool favorite=IsFavorite(tab->GetContents());
    switch(CardMoveFor(!tab->IsPinned(),move.to_today,/*same_profile=*/true,SpaceForTab(move.from_window.get(),tab)==move.to_space,favorite,move.to_favorites)) {
     case CardMove::kToFavorites:
      break;
     case CardMove::kToToday:
     case CardMove::kTodayToToday:
      // A pin is unpinned, a tab of another Space changes Space; neither is closed or archived.
      note=MoveTabToTodayAt(move.from_window.get(),tab,move.to_space,move.today_before.get(),after.get(),together());
      after=dragged[at];
      break;
     case CardMove::kTodayToPinned:
      note=PinTodayTabAt(move.from_window.get(),tab,move.to_space,move.list,move.before,move.first,together());
      break;
     case CardMove::kPinnedPlace:
      // The same Space: reordered, nested or taken out of a folder, as a drag in the sidebar does it.
      note=PlaceSpaceRow(move.from_window.get(),move.to_space,tab,std::string(),TabFolder(tab->GetContents()),move.list,move.before,move.first);
      break;
     case CardMove::kPinnedToSpace:
      note=MovePinToSpaceAt(move.from_window.get(),tab,move.to_space,move.list,move.before,move.first,together());
      break;
     case CardMove::kAcrossProfiles:
      break;
    }
    if(!note.empty()) break;
    some=true;
   }
  }
  if(!note.empty() && shown && shown->GetWindow()) ShowProfileNote(shown->GetWindow()->GetNativeWindow(),some?u"Not everything was moved":u"Nothing was moved",note);
  if(!self) return;
  // The grid has the new Favorite before its slot closes, so that nothing jumps.
  FavoritesNow favorites;
  for(const auto& slot:self->cards_) self->RefreshFavorites(slot,favorites);
  self->EndFavoritesDrag();
  self->Queue();
 },weak_.GetWeakPtr(),window_,std::move(move)));
}
// What a card's header shows that a refresh compares (see SpacesPage::RefreshCards): the Space's name and icon, its Profile's name and icon, and whether a window of the Profile is
// open (the buttons are enabled then). The rows are not in it: the card's list compares them with its own (sidebar_outline_model.h DiffOutline) and changes only the rows that differ.
// A Space's look is not in it either: a card paints itself again for that (LooksMayHaveChanged).
std::string SpaceCardSignature(Profile* profile,BrowserWindowInterface* target,const base::DictValue& record,const std::string& id) {
 return id+"|"+*record.FindString("name")+"|"+base::UTF16ToUTF8(SpaceIcon(record))+"|"+profile->GetPrefs()->GetString(kProfileEmojiPref)+"|"+
   base::UTF16ToUTF8(LocalProfileDisplayName(profile))+(target?"|w"+std::to_string(target->GetSessionID().id()):"|n");
}
SpacesPage* SpacesPageOf(BrowserWindowInterface* browser) {
 auto* view=browser?BrowserView::GetBrowserViewForBrowser(browser):nullptr;
 return view?FindLibraryControl<SpacesPage>(view->crescent_sidebar()):nullptr;
}
void ShowPageWith(BrowserWindowInterface* browser,LibraryPage page,std::optional<SpacesPageState> kept);
// The window a hand-over left behind shows its own sidebar when it comes back by another way. (Not when it has come back already: a page opened in it since is the person's.)
void CloseLibraryOnceHidden(Window s) { if(s && IsHiddenByHandOff(s.get())) CloseLibrary(s.get()); }
// A row or a tile of the Spaces page of `s` has shown its page in `w`: the Spaces page stays as it is, and only the page beside it and the theme are others. Within a window there is nothing left to
// do. A card of another Profile is of that Profile's window, which takes over this one's place (profile_handoff.h): it shows the Spaces page too, in the same state (its scrolls, the sections folded, the row
// with the keyboard; a folder is open or shut as its Space has it), so that it is one page to the person. `then` runs when the window shows.
void StayOnSpacesPage(Window s,Window w,base::OnceClosure then=base::OnceClosure()) {
 if(!w) return;
 auto* page=s?SpacesPageOf(s.get()):nullptr;
 if(!s) w->GetWindow()->Activate();
 if(!s || s.get()==w.get()) {if(then) std::move(then).Run();return;}
 std::optional<SpacesPageState> state;
 if(page) state=page->State();
 // (made before the window shows; where it is scrolled is set again once the window has this one's size)
 if(state) ShowPageWith(w.get(),LibraryPage::kSpaces,state); else CloseLibrary(w.get());
 HandOffToWindow(s.get(),w.get(),base::BindOnce([](Window s,Window w,base::OnceClosure then){
  CloseLibraryOnceHidden(s);
  if(then && w && w->GetWindow()->IsVisible()) std::move(then).Run();
 },s,w,std::move(then)),base::BindOnce([](std::optional<SpacesPageState> state,BrowserWindowInterface* w){
  if(auto* page=state?SpacesPageOf(w):nullptr) page->RestoreNow(*state);
 },state));
}
// The same for a Profile that has no window: one is made, on the Space `space`. `then` runs with it, `shown` once it shows.
void StayOnSpacesPageOfClosedProfile(Window s,const base::FilePath& path,const std::string& space,base::OnceCallback<void(BrowserWindowInterface*)> then,base::OnceClosure shown=base::OnceClosure()) {
 if(!s) return;
 std::optional<SpacesPageState> state;
 if(auto* page=SpacesPageOf(s.get())) state=page->State();
 HandOffToProfileSettled(s.get(),path,space,base::BindOnce([](std::optional<SpacesPageState> state,base::OnceCallback<void(BrowserWindowInterface*)> then,BrowserWindowInterface* window){
  if(!window) return;
  if(state) ShowPageWith(window,LibraryPage::kSpaces,state);
  if(then) std::move(then).Run(window);
 },state,std::move(then)),base::BindOnce([](Window s,base::OnceClosure shown){
  CloseLibraryOnceHidden(s);
  if(shown) std::move(shown).Run();
 },s,std::move(shown)));
}
// The Space of a card is shown beside the page (an imported pin of it that waits is made then).
void ShowSpaceOnPage(Window s,Window w,base::FilePath path,std::string id) {
 base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window s,Window w,base::FilePath path,std::string id){
  if(!w) {StayOnSpacesPageOfClosedProfile(s,path,id,{});return;}
  if(ActiveSpace(w.get())!=id && !SwitchSpace(w.get(),id)) return;
  StayOnSpacesPage(s,w);
 },s,w,path,id));
}
// A click on a folder's row of a card opens or shuts it there; on an imported pin that waits (in a folder, or at the top of the Space), shows the Space (the pin is made then; one in a
// folder opens that folder in the sidebar); on a pin, shows its Space and the tab. The Spaces page stays for all of them; the card's name is what enters a Space alone.
void ShowFolderOfCard(Window s,Window w,base::FilePath path,std::string id,std::string folder_id) {
 base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window s,Window w,base::FilePath path,std::string id,std::string folder_id){
  auto* manager=g_browser_process->profile_manager();
  auto* profile=manager?manager->GetProfileByPath(path):nullptr;
  if(!profile) return;
  auto* prefs=profile->GetPrefs();
  if(!HasWritableSidebarFolders(prefs)) return;
  const auto& spaces=prefs->GetDict(kWorkspaceRegistryPref);
  auto draft=prefs->GetDict(kSidebarFoldersPref).Clone();
  if(!IsFolderInSpace(draft,spaces,folder_id,id) || !ExpandSidebarFolderPath(draft,spaces,folder_id)) return;
  prefs->SetDict(kSidebarFoldersPref,std::move(draft));
  ShowSpaceOnPage(s,w,path,id);
 },s,w,path,id,folder_id));
}
void ShowPinOfCard(Window s,Window w,base::WeakPtr<tabs::TabInterface> tab,std::string id) {
 base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window s,Window w,base::WeakPtr<tabs::TabInterface> tab,std::string id){
  if(!w || !tab || tab->GetBrowserWindowInterface()!=w.get()) return;
  if(ActiveSpace(w.get())!=id && !SwitchSpace(w.get(),id,tab.get())) return;
  const int index=tab?w->GetTabStripModel()->GetIndexOfTab(tab.get()):TabStripModel::kNoTab;if(index>=0) w->GetTabStripModel()->ActivateTabAt(index);
  StayOnSpacesPage(s,w);
 },s,w,tab,id));
}
// A Favorite or a pin of a Profile that has no window: a window of it is made as for a click on its Space's icon, and shows the page once its tabs are back (looked for as long as they are being brought back, and a moment
// longer). Another tab the person goes to in that window meanwhile stays in front, and a newer choice takes this one's place.
class PageWhenBack : public ui::EventObserver {
 public:
  static void Ask(BrowserWindowInterface* window,std::string id) { Current()=base::WrapUnique(new PageWhenBack(window,std::move(id))); }
 private:
  PageWhenBack(BrowserWindowInterface* window,std::string id):window_(window->GetWeakPtr()),id_(std::move(id)) {
   presses_=views::EventMonitor::CreateWindowMonitor(this,window->GetWindow()->GetNativeWindow(),{ui::EventType::kMousePressed,ui::EventType::kKeyPressed});
   timer_.Start(FROM_HERE,base::Milliseconds(100),this,&PageWhenBack::Look);
  }
  static std::unique_ptr<PageWhenBack>& Current() {
   static base::NoDestructor<std::unique_ptr<PageWhenBack>> asked;
   return *asked;
  }
  // (the tabs that come back go to the front too: only what follows a press is the person's)
  void OnEvent(const ui::Event&) override { if(window_ && !at_press_) at_press_=window_->GetTabStripModel()->GetActiveTab(); }
  void Look() {
   auto* strip=window_?window_->GetTabStripModel():nullptr;
   if(!strip || (at_press_ && *at_press_!=strip->GetActiveTab())) {Current().reset();return;}
   for(tabs::TabInterface* tab:*strip)
    if(tab->IsPinned() && TabArchiveIdentity(tab->GetContents())==id_) {strip->ActivateTabAt(strip->GetIndexOfTab(tab));Current().reset();return;}
   if(!ProfileIsRestoring(window_->GetProfile()) && --looks_<=0) Current().reset();
  }
  const Window window_;
  const std::string id_;
  int looks_=50;
  std::optional<const void*> at_press_;  // the tab in front at the first press (only compared)
  std::unique_ptr<views::EventMonitor> presses_;
  base::RepeatingTimer timer_;
};
void ShowPageOfClosedProfile(Window s,base::FilePath path,std::string space,std::string id) {
 base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window s,base::FilePath path,std::string space,std::string id){
  StayOnSpacesPageOfClosedProfile(s,path,space,base::BindOnce([](std::string id,BrowserWindowInterface* window){PageWhenBack::Ask(window,std::move(id));},id));
 },s,path,space,id));
}
// "New Tab" on a card, its row and its menu's: the Command Bar opens over the window, as the sidebar's own row does, with the card's Space beside the page. A Space the window did not show comes with its empty
// page, so that what is typed is plainly for a new tab there. `below`: "New Tab Below" of that tab's row, which
// says by itself where the page goes: the window stays as it is until one is chosen.
void NewTabOfCard(Window s,Window w,base::FilePath path,std::string id,base::WeakPtr<tabs::TabInterface> below=nullptr) {
 base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window s,Window w,base::FilePath path,std::string id,base::WeakPtr<tabs::TabInterface> below){
  if(!w) {
   auto made=std::make_shared<Window>();
   StayOnSpacesPageOfClosedProfile(s,path,id,base::BindOnce([](std::shared_ptr<Window> made,BrowserWindowInterface* window){*made=window->GetWeakPtr();},made),
     base::BindOnce([](std::shared_ptr<Window> made){if(*made) chrome::ExecuteCommand(made->get(),kCommandBarCommand);},made));
   return;
  }
  if(below) {
   StayOnSpacesPage(s,w,base::BindOnce([](Window w,std::string id,base::WeakPtr<tabs::TabInterface> below){if(w) OpenCommandBarBelow(w.get(),below.get(),id);},w,id,below));
   return;
  }
  if(ActiveSpace(w.get())!=id && !SwitchSpace(w.get(),id,/*open=*/nullptr,/*blank=*/true)) return;
  StayOnSpacesPage(s,w,base::BindOnce([](Window w){if(w) chrome::ExecuteCommand(w.get(),kCommandBarCommand);},w));
 },s,w,path,id,below));
}
// ⌘-click and ⇧-click on a card's row or tile select tabs, as in the sidebar: one more or one less, or all from the last one selected to this one as the card shows them. Only on the card of the
// Space its window shows: a selection is the window's, of the tabs that show in it.
void SelectOnCard(SpaceCard* card,Window w,const std::string& space,const SpaceOutlineRow& row,bool range,bool add) {
 tabs::TabInterface* tab=row.tab.get();
 if(!WindowShowsSpace(w.get(),space) || !tab || tab->GetBrowserWindowInterface()!=w.get() || !IsTabInActiveSpace(w.get(),tab) || IsTabAsleep(tab)) return;
 auto* model=w->GetTabStripModel();
 const auto shown=TabsAsShown(card);
 const auto from=std::ranges::find(shown,model->selection_model().anchor_tab()),to=std::ranges::find(shown,tab);
 if(!range || from==shown.end() || to==shown.end()) {
  SelectPinRow(w.get(),tab,/*range=*/false,/*toggle=*/true);
  return;
 }
 // One selection, as the sidebar makes it: ⇧ takes the place of what was selected, ⇧ with ⌘ joins it.
 std::vector<tabs::TabInterface*> tabs;
 for(const size_t at:SidebarRange(from-shown.begin(),to-shown.begin(),shown.size())) tabs.push_back(shown[at]);
 SelectTabRange(w.get(),tabs,tab,add);
}
// The divider's "↓ Clear": the Space's Today tabs close into the Archive as the sidebar's Clear Today does (ClearSpaceToday), the tabs of the card's window.
void ClearTodayOfCard(Window w,std::string id) {
 base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window w,std::string id){
  if(w) ClearSpaceToday(w.get(),id);
 },w,id));
}
// A card's Favorites, with what their pages say now; and how many go in a row (Settings > Appearance, of the card's Profile).
std::vector<SpaceOutlineRow> CardFavoritesNow(Profile* profile,BrowserWindowInterface* target) {
 auto favorites=SpaceFavorites(profile,target);
 for(auto& favorite:favorites) ReadOutlineFacts(favorite);
 return favorites;
}
int CardFavoriteColumns(Profile* profile) {
 return ParseFavoriteColumns(profile->GetOriginalProfile()->GetPrefs()->GetInteger(kFavoriteColumnsPref));
}
// A card's rows: the Space's pinned section, then its Snoozed section when it has sleeping pins (where the sidebar has it: under the pinned rows, over Today), then, when its Profile has a
// window, the divider and the Space's Today tabs in that window (SpaceTodayOutline). A card whose Profile has no window shows no Snoozed section and no Today at all (its tabs are in windows), no
// divider either. The Favorites are not among them (CardFavoritesNow).
std::vector<SpaceOutlineRow> CardRows(Profile* profile,BrowserWindowInterface* target,const std::string& space) {
 auto rows=SpaceOutline(profile,target,space);
 auto snoozed=SpaceSnoozedOutline(profile,target,space);
 rows.insert(rows.end(),std::make_move_iterator(snoozed.begin()),std::make_move_iterator(snoozed.end()));
 auto today=SpaceTodayOutline(profile,target,space);
 rows.insert(rows.end(),std::make_move_iterator(today.begin()),std::make_move_iterator(today.end()));
 for(auto& row:rows) ReadOutlineFacts(row);
 return rows;
}
// What a card's list calls when a row is clicked (or Return is pressed on it).
void ActivateCardRow(SpacesPage* page,SpaceCard* card,Window s,Window w,base::FilePath path,std::string id,const SpaceOutlineRow& row) {
 switch(row.kind) {
  case SpaceOutlineRow::Kind::kFolder:
   // It opens or shuts in the sidebar and here: one folder. (Once this press is over: the rows are built again by it.)
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::FilePath path,std::string id,std::string folder){
    auto* manager=g_browser_process->profile_manager();
    ToggleSpaceFolder(manager?manager->GetProfileByPath(path):nullptr,id,folder);
   },path,id,row.id));
   break;
  case SpaceOutlineRow::Kind::kSnoozeHeader:
   page->ToggleSnoozed(card,row.id);
   break;
  case SpaceOutlineRow::Kind::kNewTab:
   NewTabOfCard(s,w,path,id);
   break;
  case SpaceOutlineRow::Kind::kFavorite:
   if(row.tab) ShowPinOfCard(s,w,row.tab,id); else ShowPageOfClosedProfile(s,path,id,row.id);
   break;
  case SpaceOutlineRow::Kind::kPin:
  case SpaceOutlineRow::Kind::kToday:
  case SpaceOutlineRow::Kind::kSnoozed:
   // (opening a snoozed pin wakes it, as a click on its row in the sidebar does)
   ShowPinOfCard(s,w,row.tab,id);
   break;
  case SpaceOutlineRow::Kind::kDivider:
   ClearTodayOfCard(w,id);
   break;
  case SpaceOutlineRow::Kind::kPending:
   if(!w && !row.address.empty()) ShowPageOfClosedProfile(s,path,id,row.id);  // (a pin its Profile keeps while it has no window)
   else if(row.list.empty()) ShowSpaceOnPage(s,w,path,id); else ShowFolderOfCard(s,w,path,id,row.list);
   break;
 }
}
// The card of one Space of the row: the Profile, the window its buttons act through, and the Space's record; false for a slot that has no card (no Profile loaded for it, a Profile
// that cannot write its Spaces, a Space that is gone). `targets` remembers each Profile's window.
bool ResolveSpaceCard(const SpaceRowEntry& slot,std::map<Profile*,BrowserWindowInterface*>& targets,Profile*& profile,BrowserWindowInterface*& target,const base::DictValue*& found) {
 auto* manager=g_browser_process->profile_manager();
 profile=manager?manager->GetProfileByPath(slot.profile):nullptr;
 if(slot.space.empty() || !profile || profile->IsOffTheRecord() || !HasWritableWorkspaceRegistry(profile->GetPrefs())) return false;
 if(!targets.contains(profile)) {
  BrowserWindowInterface* window=nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
    if(candidate->GetProfile()==profile && candidate->GetType()==BrowserWindowInterface::TYPE_NORMAL) {window=candidate;return false;}return true;
  });
  targets[profile]=window;
 }
 // A loaded Profile with no normal window still has its column, from its registry; its
 // buttons then act as the footer's icon does (SelectSpaceFromIcon).
 target=targets[profile];
 const auto& registry=profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
 const auto* spaces=registry.FindList("spaces");if(!spaces) return false;
 found=nullptr;
 for(const auto& value:*spaces) if(*value.GetDict().FindString("id")==slot.space) found=&value.GetDict();
 return found!=nullptr;
}
// One Space's column: its header, its rows and its footer. `at`: its place among the board's cards (the end when empty).
SpaceCard* BuildSpaceCard(SpacesPage* page,BrowserWindowInterface* browser,views::View* board,std::optional<size_t> at,const SpaceRowEntry& slot,Profile* profile,BrowserWindowInterface* target,const base::DictValue& found) {
  const Window window=target?target->GetWeakPtr():Window();
  const auto source=browser->GetWeakPtr();
  const base::FilePath path=slot.profile;
  const auto& record=found;const auto id=slot.space;
  const std::string key=SpaceRowProfileName(slot.profile)+"/"+id;
  // The Space's own look, as it paints (a preview of the theme editor too), or its Profile's theme.
  const auto tokens=SpaceThemeTokens(profile,id);
  auto owned=std::make_unique<SpaceCard>(tokens,key);
  auto* card=at?board->AddChildViewAt(std::move(owned),*at):board->AddChildView(std::move(owned));
  card->SetMode(ReadThemeSettings(profile->GetOriginalProfile()->GetPrefs()).prism_mode);
  card->SetPreferredSize(gfx::Size(kSpacesCardMax,1));
  card->SetPaintToLayer();card->layer()->SetFillsBoundsOpaquely(false);
  card->layer()->SetRoundedCornerRadius(gfx::RoundedCornersF(14));card->layer()->SetMasksToBounds(true);

  auto* card_layout=card->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
    gfx::Insets::TLBR(kCardInset,kCardInset,kCardInset,kCardInset-kFolderRowOverhang),0));
  // (the rows' list goes that much further than the rest of the column: a folder's row does, as in the sidebar)
  const gfx::Insets column=gfx::Insets::TLBR(0,0,0,kFolderRowOverhang);
  const auto name=base::UTF8ToUTF16(*record.FindString("name"));
  const auto profile_emoji=base::UTF8ToUTF16(profile->GetPrefs()->GetString(kProfileEmojiPref));
  auto icon=SpaceIcon(record);if(icon.empty()) icon=profile_emoji;
  // Entering the Space alone, out of the Spaces page: the card's title.
  const base::RepeatingClosure show_space=base::BindRepeating([](Window s,Window w,base::FilePath path,std::string id){
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window s,Window w,base::FilePath path,std::string id){
    if(!w) {
     // No window of that Profile: as a click on the footer's icon (it is loaded, the window is handed over).
     if(s) {CloseLibrary(s.get());SelectSpaceFromIcon(s.get(),path,id);}
     return;
    }
    if(s) CloseLibrary(s.get());
    CloseLibrary(w.get());SwitchSpace(w.get(),id);
    if(s) HandOffToWindow(s.get(),w.get()); else w->GetWindow()->Activate();
   },s,w,path,id));
  },source,window,path,id);
  // The Favorites, at the top as in the sidebar. (A grid of more rows than the sidebar would keep on top of its list scrolls on its own.)
  CardFavoritesHooks tiles;
  tiles.activate=base::BindRepeating(&ActivateCardRow,base::Unretained(page),base::Unretained(card),source,window,path,id);
  tiles.pressed=base::BindRepeating(&SpacesPage::Press,base::Unretained(page));
  tiles.press_ended=base::BindRepeating(&SpacesPage::EndPress,base::Unretained(page));
  tiles.dragged=base::BindRepeating([](SpacesPage* page,SpaceCard* card,views::View* tile,const SpaceOutlineRow&,const gfx::Point& press,const ui::MouseEvent& event) {
   return page->DragRow(tile,card,press,event);
  },base::Unretained(page),base::Unretained(card));
  tiles.released=base::BindRepeating([](SpacesPage* page,views::View* tile,const ui::MouseEvent& event) {
   return page->ReleaseRow(tile,event);
  },base::Unretained(page));
  // The menu its tile has in the sidebar, once this event is over (a choice may close the page).
  tiles.menu=base::BindRepeating([](SpacesPage* page,std::string id,const SpaceOutlineRow& favorite,const gfx::Point& point,ui::mojom::MenuSourceType type) {
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpacesPage> page,std::string id,base::WeakPtr<tabs::TabInterface> tab,gfx::Point point,ui::mojom::MenuSourceType type) {
    if(page && tab) ShowSidebarTabMenu(tab.get(),point,type,page.get(),id);
   },page->GetWeak(),id,favorite.tab,point,type));
  },base::Unretained(page),id);
  tiles.select=base::BindRepeating(&SelectOnCard,base::Unretained(card),window,id);
  auto grid_scroll=std::make_unique<BoardListScrollView>();crescent::UseSubtleScrollBars(grid_scroll.get());grid_scroll->SetBackgroundColor(std::nullopt);
  grid_scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
  constexpr int kMostShown=FavoriteGridHeight(kCardFavoriteRows,1)+kFavoritesRowsGap;
  grid_scroll->ClipHeightTo(0,kMostShown);
  auto* grid=grid_scroll->SetContents(std::make_unique<CardFavorites>(tokens,profile->GetWeakPtr(),CardFavoriteColumns(profile),kMostShown,std::move(tiles)));
  grid_scroll->SetProperty(views::kMarginsKey,column);
  page->TrackScroll("favorites:"+key,card->AddChildView(std::move(grid_scroll)));
  card->SetFavorites(grid);
  grid->SetFavorites(CardFavoritesNow(profile,target),CardFavoriteColumns(profile));
  card->OnRestyle(base::BindRepeating([](CardFavorites* grid,const ThemeTokens& tokens){grid->SetTokens(tokens);},base::Unretained(grid)));
  // The Space's title. Its icon is a button of its own: it opens the icon picker, which needs a window of that Profile.
  auto* title=card->AddChildView(std::make_unique<CardTitleRow>(icon.empty()?u"●":icon,name,
    base::BindRepeating([](Window w,std::string id){if(w) ShowSpaceIconPicker(w.get(),id);},window,id),show_space,
    base::BindRepeating([](Window s,base::FilePath path,std::string id,views::View* button){if(s) ShowSpaceMenu(s.get(),path,id,button,gfx::Point(),/*context_menu=*/false);},source,path,id),tokens));
  title->SetProperty(views::kMarginsKey,gfx::Insets::TLBR(kSpaceTitleMarginV,kSpaceTitleMarginH,kSpaceTitleMarginV,0));  // (it ends where a folder's row does)
  auto* icon_button=title->icon();
  icon_button->SetEnabled(target!=nullptr);
  icon_button->GetViewAccessibility().SetName(u"Choose Space Icon: "+name);
  icon_button->SetTooltipText(target?u"Choose Space Icon":u"Choose Space Icon (open a window of this Profile first)");
  page->Track("edit:"+key,icon_button);
  auto* space_title=title->name();
  space_title->GetViewAccessibility().SetName(u"Show Space: "+name);
  page->Track("title:"+key,space_title);
  title->options()->GetViewAccessibility().SetName(u"Space options: "+name);
  title->options()->SetTooltipText(u"Space options");
  page->Track("options:"+key,title->options());
  card->OnRestyle(base::BindRepeating([](CardTitleRow* title,const ThemeTokens& tokens){title->SetTokens(tokens);},base::Unretained(title)));
  // Right-click on the title, the footer or the empty ground: the Space's menu, which has Delete Space. (A Favorite and a row have their own.)
  card->SetContextMenu(base::BindRepeating([](Window s,base::FilePath path,std::string id,views::View* anchor,const gfx::Point& point){
    if(s) ShowSpaceMenu(s.get(),path,id,anchor,point,/*context_menu=*/true);
  },source,path,id));
  for(views::View* part:{static_cast<views::View*>(title),static_cast<views::View*>(icon_button),static_cast<views::View*>(space_title),static_cast<views::View*>(title->options())}) part->set_context_menu_controller(card);
  auto items=std::make_unique<BoardListScrollView>();crescent::UseSubtleScrollBars(items.get());items->SetBackgroundColor(std::nullopt);
  // As tall as its rows: without this the list is as tall as what shows of it, and a Space with more rows than that cannot be scrolled.
  items->SetUseContentsPreferredSize(true);
  // The rows are as wide as the card; a long title ends in an ellipsis, never a bar.
  items->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
  // The card's rows: a list that builds views only for the rows that show (sidebar_row_list.h). A click on a row does what ActivateCardRow says; a press, a drag and a release are the page's.
  SidebarRowListHooks hooks;
  hooks.activate=base::BindRepeating(&ActivateCardRow,base::Unretained(page),base::Unretained(card),source,window,path,id);
  hooks.pressed=base::BindRepeating([](SpacesPage* page,bool draggable) {
   if(draggable) page->Press(); else page->EndPress();
  },base::Unretained(page));
  hooks.press_ended=base::BindRepeating(&SpacesPage::EndPress,base::Unretained(page));
  hooks.select=base::BindRepeating(&SelectOnCard,base::Unretained(card),window,id);
  // The "x" on a Today row closes its page into the Archive, once this press is over.
  hooks.close_row=base::BindRepeating([](const SpaceOutlineRow& row) {
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<tabs::TabInterface> tab) {
    if(tab) CloseTodayRow(tab.get());
   },row.tab));
  });
  // The slashed alarm clock on a snoozed row wakes its pin; "Wake All" on the Snoozed header wakes the card's Space's sleeping pins in the card's window (whichever Space that window shows), once this
  // press is over. The card is looked at again at once (the sidebar's own refresh follows a moment later).
  hooks.wake_row=base::BindRepeating([](SpacesPage* page,const SpaceOutlineRow& row) {
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpacesPage> page,base::WeakPtr<tabs::TabInterface> tab) {
    if(tab && IsTabAsleep(tab.get())) WakeTab(tab.get());
    if(page) page->CheckSnoozed();
   },page->GetWeak(),row.tab));
  },base::Unretained(page));
  hooks.wake_all=base::BindRepeating([](SpacesPage* page,Window w,std::string id) {
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpacesPage> page,Window w,std::string id) {
    if(w) WakeSpaceSnoozed(w.get(),id);
    if(page) page->CheckSnoozed();
   },page->GetWeak(),w,id));
  },base::Unretained(page),window,id);
  // The menu the sidebar opens for the same thing, once this event is over (a choice may close the page). What has none there (a line, New Tab, a pin that is no tab yet) opens nothing.
  hooks.menu=base::BindRepeating([](SpacesPage* page,Window w,const SpaceOutlineRow& row,base::WeakPtr<tabs::TabInterface> tab,const gfx::Point& point,ui::mojom::MenuSourceType type) {
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpacesPage> page,Window w,std::string folder,base::WeakPtr<tabs::TabInterface> tab,gfx::Point point,ui::mojom::MenuSourceType type) {
    if(!page) return;
    if(tab) ShowSidebarTabMenu(tab.get(),point,type,page.get());
    else if(w && !folder.empty()) ShowSidebarFolderMenu(w.get(),folder,page.get(),point,type);
   },page->GetWeak(),w,row.kind==SpaceOutlineRow::Kind::kFolder?row.id:std::string(),tab,point,type));
  },base::Unretained(page),window);
  hooks.dragged=base::BindRepeating([](SpacesPage* page,SpaceCard* card,views::View* row,const SpaceOutlineRow&,const gfx::Point& press,const ui::MouseEvent& event) {
   return page->DragRow(row,card,press,event);
  },base::Unretained(page),base::Unretained(card));
  hooks.released=base::BindRepeating([](SpacesPage* page,views::View* row,const ui::MouseEvent& event) {
   return page->ReleaseRow(row,event);
  },base::Unretained(page));
  auto list=std::make_unique<SidebarRowList>(tokens,profile->GetWeakPtr(),std::move(hooks));
  SidebarRowList* row_list=list.get();
  auto outline=CardRows(profile,target,id);
  auto* items_view=items.get();
  items->SetContents(std::move(list));card_layout->SetFlexForView(card->AddChildView(std::move(items)),1);
  card->SetList(items_view,row_list);
  row_list->SetScrollView(items_view);
  // Now, and when the card's look changes: a few times a second at most while a colour is dragged, for each new one makes Chromium work out all of its colours.
  const auto label_colors=base::BindRepeating([](SidebarRowList* list,std::string id) {
   list->SetLabelColors(SpaceLabelColorsOf(list->profile().get(),id));
  },base::Unretained(row_list),id);
  label_colors.Run();
  card->OnRestyle(base::BindRepeating([](SpaceCard* card,base::RepeatingClosure label_colors,const ThemeTokens&) {
   if(!card->label_colors_due().IsRunning()) card->label_colors_due().Start(FROM_HERE,base::Milliseconds(120),label_colors);
  },base::Unretained(card),label_colors));
  card->SetRows(std::move(outline),page->folded());
  page->TrackScroll(key,items_view);
  // The footer: its own row under the list, a thin line above it. The drag handle and the Space's Profile are at its start, the theme and "⋯", which opens the Space's menu, at its end.
  auto* footer=card->AddChildView(std::make_unique<views::View>());
  footer->SetProperty(views::kMarginsKey,column);
  footer->SetBorder(views::CreateSolidSidedBorder(gfx::Insets::TLBR(1,0,0,0),SkColorSetA(tokens.text,36)));
  card->OnRestyle(base::BindRepeating([](views::View* footer,const ThemeTokens& tokens){footer->SetBorder(views::CreateSolidSidedBorder(gfx::Insets::TLBR(1,0,0,0),SkColorSetA(tokens.text,36)));},base::Unretained(footer)));
  auto* footer_layout=footer->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets::TLBR(6,0,0,0),0));
  footer_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  auto* handle=footer->AddChildView(std::make_unique<SpaceCardHandle>(page,card,name));
  page->Track("move:"+key,handle);
  // The Profile chip: the Space's Profile, as a pill; it opens the list of Profiles (the Space menu's Set Profile ▸ and New Profile…).
  const auto profile_name=LocalProfileDisplayName(profile);
  auto* chip=footer->AddChildView(std::make_unique<SpaceProfileChip>(base::RepeatingClosure(),(profile_emoji.empty()?u"":profile_emoji+u" ")+ShortProfileName(profile_name,6),tokens));
  // Compact: a long name ends in an ellipsis rather than pushing the others out of the footer.
  chip->SetPreferredSize(gfx::Size(std::min(chip->GetPreferredSize().width(),68),24));
  // On a narrow card the chip is the Profile's emoji (or first letter) alone.
  // (the first character of the name, whole: a pair of surrogates is one; no ellipsis)
  std::u16string chip_brief=profile_emoji;
  if(chip_brief.empty()) {
   const size_t first=(profile_name.size()>1 && profile_name[0]>=0xD800 && profile_name[0]<=0xDBFF && profile_name[1]>=0xDC00 && profile_name[1]<=0xDFFF)?2:1;
   chip_brief=profile_name.empty()?u"P":profile_name.substr(0,first);
  }
  card->OnCompact(base::BindRepeating([](SpaceProfileChip* chip,std::u16string full,std::u16string brief,std::u16string accessible,bool compact) {
    chip->SetText(compact?brief:full);
    // (SetText names the button by its text: the chip is named by its Profile and what it does)
    chip->GetViewAccessibility().SetName(accessible);
    chip->SetPreferredSize(std::nullopt);
    chip->SetPreferredSize(gfx::Size(std::min(chip->GetPreferredSize().width(),68),24));
  },base::Unretained(chip),(profile_emoji.empty()?u"":profile_emoji+u" ")+ShortProfileName(profile_name,6),chip_brief,u"Profile: "+profile_name+u". Change Profile"));
  card->SetCompact(page->CardsCompact());
  chip->SetCallback(base::BindRepeating([](Window s,base::FilePath path,std::string id,views::View* chip){
    if(s) ShowSpaceProfileMenu(s.get(),path,id,chip);
  },source,path,id,base::Unretained(chip)));
  chip->GetViewAccessibility().SetName(u"Profile: "+profile_name+u". Change Profile");
  chip->SetTooltipText(u"Profile: "+profile_name+u". Change Profile");
  page->Track("profile:"+key,chip);
  card->OnRestyle(base::BindRepeating([](SpaceProfileChip* chip,const ThemeTokens& tokens){chip->SetTokens(tokens);},base::Unretained(chip)));
  auto* spacer=footer->AddChildView(std::make_unique<views::View>());footer_layout->SetFlexForView(spacer,1);
  // The theme editor for this Space, at the button; it needs a window of the Space's Profile. It does not move that window to the Space: the card shows the preview.
  auto* brush=footer->AddChildView(std::make_unique<LibraryTextButton>(base::RepeatingClosure(),u""));
  brush->SetBorder(views::CreateEmptyBorder(gfx::Insets(1)));brush->SetPreferredSize(gfx::Size(28,28));brush->SetMinSize(gfx::Size(28,28));
  brush->SetImageModel(views::Button::STATE_NORMAL,ui::ImageModel::FromVectorIcon(kBrushFilledIcon,SkColor(tokens.text),16));
  brush->SetImageModel(views::Button::STATE_DISABLED,ui::ImageModel::FromVectorIcon(kBrushFilledIcon,SkColorSetA(tokens.text,90),16));
  brush->SetCallback(base::BindRepeating([](Window w,std::string id,views::View* button){
    if(w) ShowSpaceThemeEditor(w.get(),id,button,base::OnceClosure(),/*show_space=*/false);
  },window,id,base::Unretained(brush)));
  brush->SetEnabled(target!=nullptr);
  brush->GetViewAccessibility().SetName(u"Edit Theme: "+name);
  brush->SetTooltipText(target?u"Edit Theme":u"Edit Theme (open a window of this Profile first)");
  brush->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
  page->Track("theme:"+key,brush);
  card->OnRestyle(base::BindRepeating([](LibraryTextButton* button,const ThemeTokens& tokens){
    button->SetImageModel(views::Button::STATE_NORMAL,ui::ImageModel::FromVectorIcon(kBrushFilledIcon,SkColor(tokens.text),16));
    button->SetImageModel(views::Button::STATE_DISABLED,ui::ImageModel::FromVectorIcon(kBrushFilledIcon,SkColorSetA(tokens.text,90),16));
  },base::Unretained(brush)));
  auto* more=footer->AddChildView(std::make_unique<LibraryTextButton>(base::RepeatingClosure(),u""));
  more->SetBorder(views::CreateEmptyBorder(gfx::Insets(1)));more->SetPreferredSize(gfx::Size(28,28));more->SetMinSize(gfx::Size(28,28));
  more->SetImageModel(views::Button::STATE_NORMAL,ui::ImageModel::FromVectorIcon(views::kMoreHorizIcon,kColorToolbarButtonIcon,16));
  more->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
  more->GetViewAccessibility().SetName(u"Space options: "+name);
  more->SetTooltipText(u"Space options");
  // The Space's own menu, the one a right-click on its icon in the Space bar opens, from the button: above it and back from it, as the card is at the foot.
  more->SetCallback(base::BindRepeating([](Window s,base::FilePath path,std::string id,views::View* button) {
    if(s) ShowSpaceMenu(s.get(),path,id,button,gfx::Point(),/*context_menu=*/false,base::RepeatingClosure(),SpaceMenuPlacement::kAboveBack);
  },source,path,id,base::Unretained(more)));
  page->Track("more:"+key,more);
  // The footer's two icons are drawn in the card's own text colour, as its rows are: they read on a dark Space and on a light one alike (the
  // window's toolbar colour follows the window's look, not the card's).
  const auto footer_icons=[](views::LabelButton* handle,views::LabelButton* more,const ThemeTokens& tokens) {
   const SkColor ink=SkColor(tokens.text),faint=SkColorSetA(tokens.text,90);
   handle->SetImageModel(views::Button::STATE_NORMAL,ui::ImageModel::FromVectorIcon(kMoveCrossIcon,ink,18));
   handle->SetImageModel(views::Button::STATE_DISABLED,ui::ImageModel::FromVectorIcon(kMoveCrossIcon,faint,18));
   more->SetImageModel(views::Button::STATE_NORMAL,ui::ImageModel::FromVectorIcon(views::kMoreHorizIcon,ink,16));
  };
  footer_icons(handle,more,tokens);
  card->OnRestyle(base::BindRepeating(footer_icons,base::Unretained(static_cast<views::LabelButton*>(handle)),base::Unretained(static_cast<views::LabelButton*>(more))));
  page->AddCard(card,slot,handle,window,SpaceCardSignature(profile,target,record,id),key);
  page->SetInputs(key,page->InputsStamp(profile,target,id,key));
  return card;
}
// Every Space's column, in the order of the footer's row; the + after them. `kept`: what the page this one replaces had (the folders it opened).
std::unique_ptr<views::View> SpacesBoard(BrowserWindowInterface* browser,const SpacesPageState* kept) {
 auto page=std::make_unique<SpacesPage>(browser);
 if(kept) page->SetFolded(kept->folded);
 views::View* board=page->strip();
 std::map<Profile*,BrowserWindowInterface*> targets;
 const auto shown_row=CurrentSpaceRow();
 page->SetRow(shown_row);
 for(const auto& slot:shown_row) {
  Profile* profile=nullptr;BrowserWindowInterface* target=nullptr;const base::DictValue* found=nullptr;
  if(!ResolveSpaceCard(slot,targets,profile,target,found)) continue;
  BuildSpaceCard(page.get(),browser,board,std::nullopt,slot,profile,target,*found);
 }
 page->EnableHandles();
 return page;
}
// The page's cards brought up to date without building the page again: a card whose Space or Profile changed (its header) is made again; for the others the Space's rows are built again
// and compared with the card's list, which moves, adds or repaints only the rows that differ (their lists scroll where they were, the keyboard stays). False when the set or the order of
// the cards changed, or a card is held: the page is then built again.
bool SpacesPage::RefreshCards() {
 TRACE_EVENT0("views","Crescent.Library.RefreshCards");
 if(!window_ || pressed_ || drag_ || row_drag_ || restore_ || !GetWidget()) return false;
 const auto shown_row=CurrentSpaceRow();
 if(shown_row!=row_) return false;
 struct Now {SpaceRowEntry slot;raw_ptr<Profile> profile;raw_ptr<BrowserWindowInterface> target;raw_ptr<const base::DictValue> record;std::string key;std::string signature;};
 std::map<Profile*,BrowserWindowInterface*> targets;
 std::vector<Now> now;
 std::vector<std::string> now_keys,now_signatures,shown_keys,shown_signatures;
 for(const auto& slot:shown_row) {
  Profile* profile=nullptr;BrowserWindowInterface* target=nullptr;const base::DictValue* found=nullptr;
  if(!ResolveSpaceCard(slot,targets,profile,target,found)) continue;
  const std::string key=SpaceRowProfileName(slot.profile)+"/"+slot.space;
  std::string signature=SpaceCardSignature(profile,target,*found,slot.space);
  now_keys.push_back(key);now_signatures.push_back(signature);
  now.push_back({slot,profile,target,found,key,std::move(signature)});
 }
 for(const auto& slot:cards_) {shown_keys.push_back(slot.key);shown_signatures.push_back(slot.signature);}
 const auto plan=PlanCardRefresh(shown_keys,now_keys,shown_signatures,now_signatures);
 if(plan.whole) return false;
 // (the rows of every card are read again below; but one that says what it did may have another icon)
 const auto spoke=std::exchange(spoke_,{});
 any_spoke_=false;
 FavoritesNow favorites;
 for(const size_t index:plan.changed) ReplaceCard(index,now[index].slot,now[index].profile,now[index].target,*now[index].record);
 for(size_t index=0;index<now.size() && index<cards_.size();++index) {
  if(std::ranges::find(plan.changed,index)!=plan.changed.end()) continue;
  SidebarRowList* list=cards_[index].card->row_list();
  if(!list) continue;
  const bool favorites_moved=RefreshFavorites(cards_[index],favorites);
  if(!spoke.empty()) {
   list->RefreshFacts(&spoke);
   cards_[index].card->favorites()->RefreshFacts(spoke);
  }
  // What this card's rows are built from has not changed since they were: nothing is walked, built or compared.
  const std::string stamp=InputsStamp(now[index].profile,now[index].target,now[index].slot.space,cards_[index].key);
  if(!favorites_moved && inputs_[cards_[index].key]==stamp) {
   // (what its rows are built from is as it was; what they say may not be: a title, the page in front, a button)
   list->RefreshFacts();
   // (but for what a shut folder keeps in view, which follows the page in front and those that are loaded)
   if(!list->TakeKeptStale()) continue;
  }
  inputs_[cards_[index].key]=stamp;
  TRACE_EVENT0("views","Crescent.Library.CardRows");
  auto outline=CardRows(now[index].profile,now[index].target,now[index].slot.space);
  cards_[index].card->SetRows(std::move(outline),folded_);
 }
 return true;
}
bool SpacesPage::RefreshFavorites(const CardSlot& slot,FavoritesNow& now) {
 auto* grid=slot.card->favorites();
 Profile* profile=grid->profile().get();
 if(!profile) return false;
 // (the cards of a Profile are all shown from one window)
 auto found=now.find(profile);
 if(found==now.end()) found=now.emplace(profile,CardFavoritesNow(profile,slot.window.get())).first;
 return grid->SetFavorites(found->second,CardFavoriteColumns(profile));
}
bool SpacesPage::FavoriteCameOrWent(const std::set<int64_t>& tabs) const {
 for(const int64_t handle:tabs) {
  tabs::TabInterface* tab=tabs::TabHandle(static_cast<int32_t>(handle)).Get();
  if(!tab) continue;
  const bool favorite=tab->IsPinned() && IsFavorite(tab->GetContents());
  for(const auto& slot:cards_) {
   if(slot.window.get()!=tab->GetBrowserWindowInterface()) continue;
   if(std::ranges::any_of(slot.card->favorites()->favorites(),[handle](const SpaceOutlineRow& row){return row.handle==handle;})!=favorite) return true;
  }
 }
 return false;
}
void SpacesPage::BlankTabsFilled(const std::set<int64_t>& tabs) {
 for(const int64_t handle:tabs) {
  tabs::TabInterface* tab=tabs::TabHandle(static_cast<int32_t>(handle)).Get();
  if(!tab || tab->IsPinned() || tab->IsSplit()) continue;
  BrowserWindowInterface* window=tab->GetBrowserWindowInterface();
  for(const auto& slot:cards_) {
   const auto* list=slot.window.get()==window && slot.entry.space==SpaceForTab(window,tab)?slot.card->row_list():nullptr;
   if(list && std::ranges::any_of(list->rows(),[tab](const SpaceOutlineRow& row){return row.tab.get()==tab;})==IsSpaceFiller(tab)) TodayChanged(window->GetTabStripModel());
  }
 }
}
// The card at `index` made again, in its place; what it held (its list's scroll, the control that had the keyboard) is put back once the board is laid out.
void SpacesPage::ReplaceCard(size_t index,const SpaceRowEntry& slot,Profile* profile,BrowserWindowInterface* target,const base::DictValue& record) {
 TRACE_EVENT0("views","Crescent.Library.ReplaceCard");
 const std::string key=cards_[index].key;
 SpacesPageState state;
 state.scroll_x=scroller_->CurrentOffset().x();
 state.folded=folded_;
 const views::View* focused=GetFocusManager()?GetFocusManager()->GetFocusedView():nullptr;
 for(const auto& [name,view]:tracked_) if(view==focused && SpaceCardOwnsKey(name,key)) state.focus=name;
 std::string focused_row;
 if(auto* list=cards_[index].card->row_list()) focused_row=list->FocusedKey();
 const std::string focused_tile=cards_[index].card->favorites()->FocusedId();
 const auto of_card=[&](const std::string& name){return name==key || name=="favorites:"+key;};  // (its list, and its Favorites)
 for(const auto& [name,scroll]:scrolls_) if(of_card(name)) state.card_scroll[name]=scroll->CurrentOffset().y();
 std::erase_if(tracked_,[&](const auto& entry){return SpaceCardOwnsKey(entry.first,key);});
 std::erase_if(scrolls_,[&](const auto& entry){return of_card(entry.first);});
 SpaceCard* old=cards_[index].card;
 BuildSpaceCard(this,window_.get(),strip_,index,slot,profile,target,record);
 CardSlot made=std::move(cards_.back());
 cards_.pop_back();
 made.card->SetPreferredSize(gfx::Size(card_width_,1));
 made.card->SetCompact(SpaceCardChipCompact(card_width_));
 cards_[index]=std::move(made);
 strip_->RemoveChildViewT(old);
 EnableHandles();
 strip_->InvalidateLayout();
 // This page laid out now (not the window), so that the new card's list can be scrolled where the old one was.
 DeprecatedLayoutImmediately();
 for(const auto& [name,scroll]:scrolls_)
  if(const auto found=state.card_scroll.find(name);found!=state.card_scroll.end() && scroll->contents()) {
   const float down=float(std::max(0,scroll->contents()->height()-scroll->GetVisibleRect().height()));
   scroll->ScrollToOffset(gfx::PointF(0,std::clamp(found->second,0.f,down)));
  }
 if(!state.focus.empty())
  for(const auto& [name,view]:tracked_) if(name==state.focus && view->GetWidget() && view->IsDrawn()) view->RequestFocus();
 if(!focused_row.empty()) if(auto* list=cards_[index].card->row_list()) list->FocusRow(focused_row);
 if(!focused_tile.empty()) cards_[index].card->favorites()->FocusTile(focused_tile);
}
}
bool IsInLibraryPanel(const views::View* view) {
 for(;view;view=view->parent()) if(views::AsViewClass<LibraryPanel>(view)) return true;
 return false;
}
bool SpacesPageInFront() { return SpacesPageOf(DialogBrowserFor(nullptr)); }
bool SpacesPageHasCard(Profile* profile,const std::string& space) {
 auto* page=SpacesPageOf(DialogBrowserFor(nullptr));
 return page && profile && page->CardOf(SpaceRowProfileName(profile->GetPath())+"/"+space);
}
void NameFolderOnCard(Profile* profile,const std::string& space,const std::string& folder) {
 auto* page=SpacesPageOf(DialogBrowserFor(nullptr));
 if(!page || !page->GetWidget()) return;
 BeginFolderNaming(profile,folder,page->GetWidget()->GetPrimaryWindowWidget(),
   base::BindRepeating([](base::WeakPtr<SpacesPage> page,std::string key,std::string folder){if(page) page->RevealFolder(key,folder);},page->GetWeak(),SpaceRowProfileName(profile->GetPath())+"/"+space,folder));
}
bool OpenNewTabBelow(tabs::TabInterface* tab) {
 auto* window=tab?tab->GetBrowserWindowInterface():nullptr;
 if(!window || window->GetType()!=BrowserWindowInterface::TYPE_NORMAL) return false;
 // (a Favorite is of every Space: the one of the card its menu is on, else the one the window shows)
 if(NewTabOnSpacesPage(DialogBrowserFor(nullptr),window->GetProfile()->GetPath(),SpaceForNewTab(window),tab)) return true;
 // Once the menu has gone.
 base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window w,base::WeakPtr<tabs::TabInterface> tab){
  if(!w || !w->GetWindow()) return;
  if(!w->GetWindow()->IsActive()) w->GetWindow()->Activate();
  OpenCommandBarBelow(w.get(),tab.get());
 },window->GetWeakPtr(),tab->GetWeakPtr()));
 return true;
}
bool NewTabOnSpacesPage(BrowserWindowInterface* shown,const base::FilePath& profile,const std::string& space,tabs::TabInterface* below) {
 auto* page=SpacesPageOf(shown);
 const auto window=page?page->WindowOf(SpaceRowProfileName(profile)+"/"+space):std::nullopt;
 if(!window) return false;
 NewTabOfCard(shown->GetWeakPtr(),*window,profile,space,below?below->GetWeakPtr():nullptr);
 return true;
}
// The page built again now (a held card has been let go of, or none was held).
void RebuildLibrarySpaces(BrowserWindowInterface* browser) {
 TRACE_EVENT0("views", "Crescent.Library.SpacesRebuild");
 auto* view=BrowserView::GetBrowserViewForBrowser(browser);
 auto* page=view?FindLibraryControl<SpacesPage>(view->crescent_sidebar()):nullptr;
 // The cards that changed are made again; the whole page only when the Spaces on it (or their order) changed, or a card is held.
 if(page && page->RefreshCards()) return;
 if(page) ShowLibraryPage(browser,LibraryPage::kSpaces);
}
// What the rest of the browser calls (sync, prefs, Profiles): it asks the open page, which builds itself again when no card is being held.
void RefreshLibrarySpaces(BrowserWindowInterface* browser) {
  TRACE_EVENT0("views", "Crescent.Library.Refresh");
 auto* view=BrowserView::GetBrowserViewForBrowser(browser);
 if(auto* page=view?FindLibraryControl<SpacesPage>(view->crescent_sidebar()):nullptr) page->RequestRefresh();
}
void RefreshSpacesSnoozed() {
 ForEachCurrentBrowserWindowInterfaceOrderedByActivation([](BrowserWindowInterface* browser) {
  auto* view=BrowserView::GetBrowserViewForBrowser(browser);
  if(auto* page=view?FindLibraryControl<SpacesPage>(view->crescent_sidebar()):nullptr) page->CheckSnoozed();
  return true;
 });
}
void RefreshAllLibrarySpaces() {
 ForEachCurrentBrowserWindowInterfaceOrderedByActivation([](BrowserWindowInterface* browser) {
  auto* view=BrowserView::GetBrowserViewForBrowser(browser);
  if(auto* page=view?FindLibraryControl<SpacesPage>(view->crescent_sidebar()):nullptr) page->LooksMayHaveChanged();
  return true;
 });
}
void RefreshAllSnoozed(BrowserWindowInterface* browser) {
 auto* view=BrowserView::GetBrowserViewForBrowser(browser);
 if(view && view->crescent_sidebar()) RefreshAllSnoozedPanel(view->crescent_sidebar());
 // The strip's Snoozed entry (tabs on top) of every window follows the same changes.
 RefreshSnoozedTabs();
}
void ShowLibrary(BrowserWindowInterface* browser,bool downloads) {ShowLibraryPage(browser,downloads?LibraryPage::kDownloads:LibraryPage::kArchive);}
void ShowLibraryPage(BrowserWindowInterface* browser, LibraryPage page) {
 // A page that is rebuilt for a change keeps its scroll and its focus.
 std::optional<SpacesPageState> kept;
 if(page==LibraryPage::kSpaces) if(auto* old=SpacesPageOf(browser)) kept=old->State();
 ShowPageWith(browser,page,std::move(kept));
}
namespace {
// `kept`: what the Spaces page begins with: the state of the one it replaces, or of another window's that hands over to this one.
void ShowPageWith(BrowserWindowInterface* browser, LibraryPage page, std::optional<SpacesPageState> kept) {
 if(!CanUseArchive(browser)) return;
 auto* view=BrowserView::GetBrowserViewForBrowser(browser);
 if(!view || !view->crescent_sidebar()) return;
 // The Library takes the sidebar: an open Create a Space panel leaves with its draft (once this event is over: the Space it removes is the one the window shows).
 if(IsCreateSpacePanelOpen(browser)) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window w){if(w) DismissCreateSpacePanel(w.get(),/*back=*/false);},browser->GetWeakPtr()));
 auto panel=std::make_unique<LibraryPanel>();
 // The Spaces page is as wide as its cards (its own preferred width); the others are 440.
 if(page!=LibraryPage::kSpaces) panel->SetPreferredSize(gfx::Size(440,600));
 auto* layout=panel->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),8));
 auto* rail=panel->AddChildView(std::make_unique<views::View>());
 rail->SetPreferredSize(gfx::Size(112,600));
 rail->SetBackground(views::CreateSolidBackground(SkColorSetA(SK_ColorGRAY,12)));
 // Six page buttons and the back button share the rail: the gap between them is what lets them all fit in the panel's least height.
 auto* navigation=rail->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,gfx::Insets::VH(8,6),10));
 auto* top=rail->AddChildView(std::make_unique<views::View>());top->SetPreferredSize(gfx::Size(1,50));navigation->SetFlexForView(top,1);
 struct Section {LibraryPage page;const char16_t* label;raw_ptr<const gfx::VectorIcon> icon;};
 const Section sections[]={{LibraryPage::kMedia,u"Media",&vector_icons::kPhotoIcon},{LibraryPage::kDownloads,u"Downloads",&vector_icons::kDownloadIcon},
 {LibraryPage::kSpaces,u"Spaces",&kTabIcon},
 {LibraryPage::kBoosts,u"Boosts",&vector_icons::kEditIcon},{LibraryPage::kArchive,u"Archived Tabs",&kArchiveBoxIcon},
 {LibraryPage::kSnoozed,u"Snoozed",&kAlarmIcon}};
 for(const auto& section:sections) {
  rail->AddChildView(std::make_unique<LibraryNavButton>(base::BindRepeating([](Window w,LibraryPage page){
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window w,LibraryPage page){if(w) ShowLibraryPage(w.get(),page);},w,page));
  },browser->GetWeakPtr(),section.page),section.label,*section.icon,page==section.page));
 }
 auto* bottom=rail->AddChildView(std::make_unique<views::View>());navigation->SetFlexForView(bottom,1);
 auto* back=rail->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating([](Window w){
   base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window w){if(w) CloseLibrary(w.get());},w));
 },browser->GetWeakPtr()),u""));back->SetImageModel(views::Button::STATE_NORMAL,ui::ImageModel::FromVectorIcon(vector_icons::kArrowBackIcon,kColorToolbarButtonIcon,22));back->GetViewAccessibility().SetName(u"Back to Browser");back->SetTooltipText(u"Back to Browser");
 std::unique_ptr<views::View> body;
 if(page==LibraryPage::kArchive) body=CreateArchivePanel(browser);
 else if(page==LibraryPage::kSnoozed) body=CreateAllSnoozedPanel(browser);
 else if(page==LibraryPage::kSpaces) body=SpacesBoard(browser,kept?&*kept:nullptr);
 else if(page==LibraryPage::kBoosts) body=CreateBoostsPanel(browser);
 else body=std::make_unique<DownloadsView>(browser,false,base::RepeatingClosure(),base::RepeatingClosure(),page==LibraryPage::kMedia);
 auto* shown=views::AsViewClass<SpacesPage>(body.get());
 layout->SetFlexForView(panel->AddChildView(std::move(body)),1);
 view->crescent_sidebar()->SetCrescentLibrary(std::move(panel),/*sets_width=*/page==LibraryPage::kSpaces);
 if(shown && kept) shown->Restore(*kept);
}
// The button on screen the list opens from: the footer's, the tab strip's or the
// hidden sidebar's corner. Null while the Library covers the footer's.
LibraryButton* ShownListButton(BrowserView* view) {
  views::View* shown = ShownDownloadButton(view);
  if (!shown) shown = ShownDownloadCornerButton(view);
  return views::AsViewClass<LibraryButton>(shown);
}
bool OpensWaitingDownloads(BrowserWindowInterface* browser) {
  BrowserView* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view || !PageBarsReplaceToolbar(view)) return false;
  if (auto* button = ShownListButton(view)) {
    if (!button->Waiting() || button->ListPinned()) return false;
    button->ShowList();
    return true;
  }
  // No button: the Library covers the footer's, and lists the waiting ones.
  if (!view->ShouldDrawVerticalTabStrip() || IsSidebarHidden(view) || !CanUseArchive(browser) ||
      !DownloadCount(browser->GetProfile(), base::DoNothing()).waiting())
    return false;
  ShowLibrary(browser, true);
  return true;
}
}  // namespace
bool ShowWaitingDownloads(BrowserWindowInterface* browser) {
  if (OpensWaitingDownloads(browser)) return true;
  // The Downloads page opens: the person sees them there.
  if (browser) MarkDownloadsSeen(browser->GetProfile());
  return false;
}
namespace {
// Opens the window's list once Chromium's popup is gone, so that its closing
// takes the keyboard from nothing. Deletes itself then.
class ListAfterPopup : public views::WidgetObserver {
 public:
  ListAfterPopup(views::Widget* popup, base::WeakPtr<BrowserWindowInterface> window) : window_(std::move(window)) {
    popup_.Observe(popup);
  }
  void OnWidgetDestroyed(views::Widget*) override {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window) {
          BrowserView* view = window ? BrowserView::GetBrowserViewForBrowser(window.get()) : nullptr;
          if (!view || !view->GetWidget() || view->GetWidget()->IsClosed()) return;
          if (auto* button = ShownListButton(view)) button->ShowList();
          else OpensWaitingDownloads(window.get());
        }, window_));
    delete this;
  }

 private:
  base::WeakPtr<BrowserWindowInterface> window_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> popup_{this};
};
}  // namespace
bool ReturnToDownloadList(BrowserWindowInterface* browser, views::Widget* popup) {
  BrowserView* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view || !PageBarsReplaceToolbar(view) || !popup) return false;
  // Where the window's list couldn't show what the popup lists, the popup turns
  // to its own.
  auto* toolbar = DownloadToolbarUIController::From(browser);
  if (!ListStandsInFor(view, toolbar ? toolbar->bubble_controller() : nullptr, /*partial=*/false)) return false;
  // Asked again while the popup closes, there is nothing more to arrange.
  if (!popup->IsClosed()) new ListAfterPopup(popup, browser->GetWeakPtr());
  return true;
}
bool IsDownloadListOpen(const views::View* button) {
  auto* list_button = views::AsViewClass<LibraryButton>(button);
  return list_button && list_button->ListOpen();
}
namespace {
// The Library's Downloads list under `root`: never the hover list the sidebar
// may hold (SidebarDownloadsPanel), which can stay a moment after it closed.
DownloadsView* FindLibraryDownloads(views::View* root) {
  if (!root || views::IsViewClass<SidebarDownloadsPanel>(root)) return nullptr;
  if (auto* list = views::AsViewClass<DownloadsView>(root)) return list;
  for (views::View* child : root->children()) {
    if (auto* found = FindLibraryDownloads(child)) return found;
  }
  return nullptr;
}
}  // namespace
bool LibraryListsDownload(BrowserView* view, download::DownloadItem* item) {
  auto* list = view ? FindLibraryDownloads(view->crescent_sidebar()) : nullptr;
  return list && list->ShowsOnDownloadsPage(item);
}
views::View* ShownDownloadButton(BrowserView* view) {
  if (!view) return nullptr;
  for (views::View* root : {static_cast<views::View*>(view->crescent_sidebar()),
                            static_cast<views::View*>(view->tab_strip_view())}) {
    if (auto* button = FindLibraryControl<LibraryButton>(root); button && button->IsDrawn()) return button;
  }
  return nullptr;
}
std::unique_ptr<views::View> CreateLibraryButton(BrowserWindowInterface* browser) {
  return std::make_unique<LibraryButton>(browser, LibraryButton::Place::kSidebar);
}
std::unique_ptr<views::View> CreateDownloadsButton(BrowserWindowInterface* browser) {
  return std::make_unique<LibraryButton>(browser, LibraryButton::Place::kTabStrip);
}
std::unique_ptr<views::View> CreateDownloadCornerButton(BrowserWindowInterface* browser) {
  auto button = std::make_unique<LibraryButton>(browser, LibraryButton::Place::kCorner);
  // A layer of its own: it lies over the page.
  button->SetPaintToLayer();
  button->layer()->SetFillsBoundsOpaquely(false);
  return button;
}
}  // namespace crescent
