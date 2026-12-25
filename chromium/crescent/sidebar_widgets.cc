// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sidebar_widgets.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "components/vector_icons/vector_icons.h"
#include "crescent/command_bar.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_service.h"
#include "crescent/mod_widgets_profile.h"
#include "crescent/notices.h"
#include "crescent/prism_views.h"
#include "crescent/script_widgets.h"
#include "crescent/tab_appearance.h"
#include "crescent/themes.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/color/color_id.h"
#include "ui/color/color_variant.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/text_constants.h"
#include "ui/gfx/text_elider.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"
#include <native/core/config/script_widgets.h>

namespace crescent {
namespace {

// Narrower than this the sidebar is collapsed to icons: a row shows its badge, or a dot, and says the rest in its tooltip and to a screen reader.
constexpr int kCompactWidth = 72;

// The rows of the mods of this window's Profile and of the person's own programs, as one.
config::MergedWidgetSource RowsOf(const ProfileWidgets& widgets) {
  return config::MergedWidgetSource(widgets.source(), ScriptWidgets::Get().source());
}

// The row as it is now, when a click on it would still do the same. Nothing when the widget has gone, was hidden or emptied, or is another one.
std::optional<config::WidgetRow> RowNow(BrowserWindowInterface* window, const config::WidgetRow& row) {
  ConfigService* config = ConfigService::Get();
  ProfileWidgets* widgets = window ? ProfileWidgets::For(window->GetProfile()) : nullptr;
  if (!config || !widgets || !config->layout_resolved()) return std::nullopt;
  return config::CurrentRow(*config->layout_resolved(), RowsOf(*widgets), row);
}

// The entry of commands.jsonc that a click on `row` runs, as it is now; nothing when it is no such entry.
std::optional<config::CommandEntry> EntryOfClick(const config::WidgetRow& row) {
  const config::CommandEntry* entry = row.program_click == config::WidgetClick::kCommand ? CommandFileEntries::Get().Find(row.on_click) : nullptr;
  return entry ? std::optional<config::CommandEntry>(*entry) : std::nullopt;
}

// A click on the line of the person's own program: what `on_click` of layout.toml says. It is a task of its own (WidgetRowView::Run): a command may change which rows there
// are, and the row that was pressed with them. A file may have changed before this runs, so the row and the entry are looked at again: another action is not what was pressed.
void RunProgramWidgetClick(base::WeakPtr<BrowserWindowInterface> window, const config::WidgetRow& row, const std::optional<config::CommandEntry>& entry) {
  if (!window || !RowNow(window.get(), row) || EntryOfClick(row) != entry) return;
  BrowserWindowInterface* browser = window.get();
  const std::string& on_click = row.on_click;
  switch (row.program_click) {
    case config::WidgetClick::kNone:
      break;
    case config::WidgetClick::kAddress: {
      // http and https only (layout_map.cc); asked again here, as the browser reads the address.
      const GURL address(on_click);
      if (!address.is_valid() || !address.SchemeIsHTTPOrHTTPS() || address.has_username() || address.has_password()) {
        ShowTextNotice(browser, u"This widget's address cannot be opened");
        return;
      }
      NavigateParams params(browser, address, ui::PAGE_TRANSITION_AUTO_BOOKMARK);
      params.disposition = WindowOpenDisposition::kNewForegroundTab;
      Navigate(&params);
      break;
    }
    case config::WidgetClick::kCommand:
      switch (RunCommandById(browser, on_click)) {
        case CommandByIdResult::kRan:
          break;
        case CommandByIdResult::kNotRunnable:
          // No command of Crescent's: an entry of commands.jsonc or local/commands.jsonc, which runs, asks or says why not as its key does.
          RunCommandFileEntry(browser, on_click);
          break;
        case CommandByIdResult::kDisabled:
          ShowTextNotice(browser, u"This widget's command is not available now");
          break;
        case CommandByIdResult::kBusy:
          ShowTextNotice(browser, u"Choose a page for the new pane first");
          break;
      }
      break;
  }
}

// A click on a mod's line does what the mod's manifest says and nothing else.
void RunWidgetClick(BrowserWindowInterface* browser, const config::WidgetRow& row) {
  switch (row.click) {
    case config::ModWidgetClick::kPanel:
      // The command of the mod's panel. A Crescent with no such command says so.
      if (RunCommandById(browser, config::ModPanelCommandId(row.mod_id)) != CommandByIdResult::kRan) {
        ShowTextNotice(browser, u"This mod's panel cannot be opened now");
      }
      break;
    case config::ModWidgetClick::kOpen: {
      // The manifest allows https only (mod_manifest.cc); asked again here, as the browser reads the address.
      const GURL address(row.open);
      if (!address.is_valid() || !address.SchemeIs("https") || address.has_username() || address.has_password()) {
        ShowTextNotice(browser, u"This mod's address cannot be opened");
        return;
      }
      NavigateParams params(browser, address, ui::PAGE_TRANSITION_AUTO_BOOKMARK);
      params.disposition = WindowOpenDisposition::kNewForegroundTab;
      Navigate(&params);
      break;
    }
    case config::ModWidgetClick::kEvent:
      if (ProfileWidgets* widgets = ProfileWidgets::For(browser->GetProfile())) widgets->Click(row.extension_id, row.widget_id);
      break;
  }
}

class WidgetRowView : public views::Button {
  METADATA_HEADER(WidgetRowView, views::Button)

 public:
  explicit WidgetRowView(BrowserWindowInterface* browser) : window_(browser->GetWeakPtr()) {
    SetCallback(base::BindRepeating(&WidgetRowView::Run, base::Unretained(this)));
    // Reached with the keyboard as the sidebar's other rows are.
    SetFocusBehavior(FocusBehavior::ACCESSIBLE_ONLY);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(0, 6), /*between_child_spacing=*/4));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    // The mark of a mod's line: drawn by Crescent, where no text of the mod's can be.
    // On the line of the person's own program there is none, but for a small warning while the text is not up to date.
    mark_ = AddChildView(std::make_unique<views::ImageView>());
    mark_->SetImage(ui::ImageModel::FromVectorIcon(vector_icons::kChromeExtensionIcon, kColorTabForegroundInactiveFrameActive, 12));
    mark_->SetCanProcessEventsWithinSubtree(false);
    mark_->GetViewAccessibility().SetIsIgnored(true);
    text_ = AddChildView(std::make_unique<views::Label>());
    text_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    text_->SetElideBehavior(gfx::ELIDE_TAIL);
    text_->SetSubpixelRenderingEnabled(false);
    text_->SetCanProcessEventsWithinSubtree(false);
    text_->SetHandlesTooltips(false);  // the row's tooltip is the only one
    layout->SetFlexForView(text_, 1);
    badge_ = AddChildView(std::make_unique<views::Label>());
    badge_->SetSubpixelRenderingEnabled(false);
    badge_->SetCanProcessEventsWithinSubtree(false);
    badge_->SetHandlesTooltips(false);
  }

  const config::WidgetRow& shown() const { return row_; }
  // The look changed (a Space, the theme, the system's appearance).
  void Repaint() { Show(); }

  void Set(const config::WidgetRow& row) {
    if (row == row_) return;
    row_ = row;
    SetTooltipText(base::UTF8ToUTF16(row_.tooltip));
    GetViewAccessibility().SetName(base::UTF8ToUTF16(row_.accessible_name));
    GetViewAccessibility().SetDescription(base::UTF8ToUTF16(row_.tooltip));
    Show();
  }

  // views::View:
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available_size) const override {
    gfx::Size size = views::Button::CalculatePreferredSize(available_size);
    size.set_height(std::max(size.height(), SidebarRowHeight()));
    return size;
  }
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    views::Button::OnBoundsChanged(previous_bounds);
    const bool compact = width() < kCompactWidth;
    if (compact == compact_) return;
    compact_ = compact;
    Show();
  }
  void OnThemeChanged() override {
    views::Button::OnThemeChanged();
    Show();
  }
  void StateChanged(ButtonState old_state) override {
    views::Button::StateChanged(old_state);
    SetBackground(GetState() == STATE_HOVERED || GetState() == STATE_PRESSED ? views::CreateRoundedRectBackground(kColorTabBackgroundInactiveHoverFrameActive, 8) : nullptr);
  }

 private:
  void Run() {
    // Looked at again: the widget may have gone, been hidden or emptied, or become another, since the row was drawn.
    const std::optional<config::WidgetRow> current = RowNow(window_.get(), row_);
    if (!current) return;
    if (current->program) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&RunProgramWidgetClick, window_, *current, EntryOfClick(*current)));
      return;
    }
    RunWidgetClick(window_.get(), *current);
  }

  // What the labels say and their colours. Plain text: nothing in it is read as markup.
  void Show() {
    if (compact_) {
      text_->SetText(row_.badge.empty() ? u"•" : base::UTF8ToUTF16(row_.badge));
      text_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
      badge_->SetVisible(false);
    } else {
      text_->SetText(base::UTF8ToUTF16(row_.text));
      text_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      badge_->SetText(base::UTF8ToUTF16(row_.badge));
      badge_->SetVisible(!row_.badge.empty());
    }
    ui::ColorVariant color = kColorTabForegroundInactiveFrameActive;
    if (row_.program) {
      mark_->SetVisible(row_.stale);
      if (row_.stale) mark_->SetImage(ui::ImageModel::FromVectorIcon(vector_icons::kWarningFilledIcon, ui::kColorAlertMediumSeverityIcon, 12));
      color = ProgramColor();
    } else if (row_.tone == config::WidgetTone::kWarn) {
      color = ui::kColorAlertMediumSeverityText;
    } else if (row_.tone == config::WidgetTone::kAccent && window_) {
      color = SkColor(CurrentThemeTokens(window_->GetProfile()).accent);
    }
    text_->SetEnabledColor(color);
    badge_->SetEnabledColor(color);
  }

  // The colour of a program's text: by the class it gave, and dimmed while it is not up to date, whatever the class was.
  ui::ColorVariant ProgramColor() const {
    if (row_.stale) return ui::kColorDisabledForeground;
    switch (row_.mark) {
      case config::WidgetClass::kNone: break;
      case config::WidgetClass::kOk: return ui::kColorAlertLowSeverity;
      case config::WidgetClass::kWarning: return ui::kColorAlertMediumSeverityText;
      case config::WidgetClass::kCritical: return ui::kColorAlertHighSeverity;
      case config::WidgetClass::kMuted: return ui::kColorDisabledForeground;
    }
    return kColorTabForegroundInactiveFrameActive;
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  config::WidgetRow row_;
  bool compact_ = false;
  raw_ptr<views::ImageView> mark_ = nullptr;
  raw_ptr<views::Label> text_ = nullptr;
  raw_ptr<views::Label> badge_ = nullptr;
};

BEGIN_METADATA(WidgetRowView)
END_METADATA

class SidebarWidgets : public views::View {
  METADATA_HEADER(SidebarWidgets, views::View)

 public:
  SidebarWidgets(BrowserWindowInterface* browser, config::WidgetSlot slot) : window_(browser->GetWeakPtr()), slot_(slot) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), SidebarRowGap()));
    SetVisible(false);
    // A Private or Guest window has no source: it shows nothing and listens to nothing.
    ProfileWidgets* widgets = ProfileWidgets::For(browser->GetProfile());
    if (!widgets) return;
    lines_changed_ = widgets->OnChanged(base::BindRepeating(&SidebarWidgets::Refresh, base::Unretained(this)));
    if (ConfigService* config = ConfigService::Get()) config_changed_ = config->Subscribe(base::BindRepeating(&SidebarWidgets::Refresh, base::Unretained(this)));
    // The person's own programs run once for the whole browser, while some window shows a sidebar: this is one place that may.
    programs_changed_ = ScriptWidgets::Get().OnChanged(base::BindRepeating(&SidebarWidgets::Refresh, base::Unretained(this)));
    place_ = ScriptWidgets::Get().AddPlace(base::BindRepeating(&SidebarWidgets::AddShownSlot, base::Unretained(this)));
    has_place_ = true;
    look_changed_ = SubscribeShownLookChanged(base::BindRepeating(&SidebarWidgets::LookChanged, base::Unretained(this)));
    Refresh();
  }

 protected:
  // views::View:
  // The sidebar, or the window, is shown or hidden: the programs are looked at again. Posted by ScriptWidgets, as no view may be added while this is told.
  void VisibilityChanged(views::View* starting_from, bool is_visible) override {
    views::View::VisibilityChanged(starting_from, is_visible);
    if (has_place_) ScriptWidgets::Get().LookSoon();
  }
  void AddedToWidget() override {
    views::View::AddedToWidget();
    if (has_place_) ScriptWidgets::Get().LookSoon();
  }

 private:
  // Marks this slot when it can be seen now. The parent is asked and not this view, which is hidden while it has no line.
  void AddShownSlot(config::WidgetSlotsShown* shown) {
    const views::Widget* widget = GetWidget();
    if (!widget || !parent()) return;
    config::WidgetPlaceFacts facts;
    facts.window_visible = widget->IsVisible();
    facts.minimized = widget->IsMinimized();
    facts.sidebar_drawn = parent()->IsDrawn();
    facts.width = parent()->width();
    if (!config::PlaceShowsWidgets(facts)) return;
    if (slot_ == config::WidgetSlot::kSidebarTop) {
      shown->top = true;
    } else {
      shown->bottom = true;
    }
  }

  void LookChanged(const base::FilePath&, const std::string&) {
    for (views::View* child : children()) views::AsViewClass<WidgetRowView>(child)->Repaint();
  }

  WidgetRowView* RowAt(size_t index) { return views::AsViewClass<WidgetRowView>(children()[index]); }

  // The rows as layout.toml, the mods and the person's programs make them now. A row that stays (the same action) keeps its view, and with it the keyboard's focus
  // and a press under way; one that is another now is a new view, so a press on the old one is dropped.
  void Refresh() {
    std::vector<config::WidgetRow> rows;
    ConfigService* config = ConfigService::Get();
    ProfileWidgets* widgets = window_ ? ProfileWidgets::For(window_->GetProfile()) : nullptr;
    if (config && widgets && config->layout_resolved()) rows = config::BuildWidgetRows(*config->layout_resolved(), slot_, RowsOf(*widgets));
    const auto stays = [&rows](const WidgetRowView* view) {
      return std::any_of(rows.begin(), rows.end(), [view](const config::WidgetRow& row) { return row.SameAction(view->shown()); });
    };
    // The focused row goes: the focus moves to the next one that stays; with none, it is where the sidebar puts it.
    WidgetRowView* next_focus = nullptr;
    bool lost = false;
    for (size_t i = 0; i < children().size(); ++i) {
      WidgetRowView* view = RowAt(i);
      if (!lost) {
        lost = view->HasFocus() && !stays(view);
      } else if (!next_focus && stays(view)) {
        next_focus = view;
      }
    }
    bool moved = false;
    for (size_t i = children().size(); i > 0; --i) {
      if (stays(RowAt(i - 1))) continue;
      RemoveChildViewT(RowAt(i - 1));
      moved = true;
    }
    for (size_t i = 0; i < rows.size(); ++i) {
      size_t at = i;
      while (at < children().size() && !rows[i].SameAction(RowAt(at)->shown())) ++at;
      if (at == children().size()) {
        AddChildViewAt(std::make_unique<WidgetRowView>(window_.get()), i);
        moved = true;
      } else if (at != i) {
        ReorderChildView(RowAt(at), i);
        moved = true;
      }
      RowAt(i)->Set(rows[i]);
    }
    if (moved) {
      SetVisible(!rows.empty());
      PreferredSizeChanged();
    }
    if (next_focus) next_focus->RequestFocus();
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  const config::WidgetSlot slot_;
  base::CallbackListSubscription lines_changed_;
  base::CallbackListSubscription config_changed_;
  base::CallbackListSubscription look_changed_;
  base::CallbackListSubscription programs_changed_;
  base::CallbackListSubscription place_;
  bool has_place_ = false;  // false in a Private or Guest window, which runs and shows nothing
};

BEGIN_METADATA(SidebarWidgets)
END_METADATA

}  // namespace

std::unique_ptr<views::View> CreateSidebarWidgets(BrowserWindowInterface* browser, bool bottom) {
  return std::make_unique<SidebarWidgets>(browser, bottom ? config::WidgetSlot::kSidebarBottom : config::WidgetSlot::kSidebarTop);
}

}  // namespace crescent
