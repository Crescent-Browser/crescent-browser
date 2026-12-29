// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_warning_views.h"

#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/download/bubble/download_bubble_ui_controller.h"
#include "chrome/browser/download/bubble/download_bubble_utils.h"
#include "chrome/browser/download/bubble/download_display_controller.h"
#include "chrome/browser/download/download_item_model.h"
#include "chrome/browser/download/download_item_warning_data.h"
#include "chrome/browser/download/download_item_web_app_data.h"
#include "chrome/browser/download/offline_item_utils.h"
#include "chrome/browser/picture_in_picture/picture_in_picture_occlusion_tracker.h"
#include "chrome/browser/picture_in_picture/picture_in_picture_window_manager.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/views/download/bubble/download_toolbar_ui_controller.h"
#include "chrome/browser/ui/web_applications/app_browser_controller.h"
#include "components/download/public/common/download_item.h"
#include "crescent/download_choices.h"
#include "crescent/download_choices_chromium.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/base_window.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/range/range.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/link_fragment.h"
#include "ui/views/controls/progress_bar.h"
#include "ui/views/controls/styled_label.h"
#include "ui/views/layout/box_layout.h"

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;

constexpr int kWarningWidth = 280;  // As wide as the list's rows allow.
constexpr int kTextColumn = 56;     // Under a row's name: its picture and the gap.

DownloadBubbleUIController* PopupController(BrowserWindowInterface* window) {
  auto* toolbar = window ? DownloadToolbarUIController::From(window) : nullptr;
  return toolbar ? toolbar->bubble_controller() : nullptr;
}

// `window`'s popup controller, if its full list holds `item`.
DownloadBubbleUIController* PopupHolding(BrowserWindowInterface* window, const download::DownloadItem* item) {
  DownloadBubbleUIController* controller = PopupController(window);
  return controller && PopupFullListHolds(controller->update_service(), GetWebAppIdForBrowser(window), item)
             ? controller
             : nullptr;
}

// The last used window of the web app `item` came from; null for a page's own
// download, or once that app has no window.
BrowserWindowInterface* AppWindowOf(Profile* profile, download::DownloadItem* item) {
  const auto* app = DownloadItemWebAppData::Get(item);
  if (!app) return nullptr;
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetProfile() == profile && web_app::AppBrowserController::IsForWebApp(window, app->id()))
      found = window;
    return !found;
  });
  return found;
}

void Post(base::OnceClosure task) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(task));
}

// Buttons that answer a download's warning, guarded as one surface.
class DownloadChoices : public views::View {
  METADATA_HEADER(DownloadChoices, views::View)
 public:
  DownloadChoices(Window window, std::string guid, DownloadFacts shown)
      : window_(std::move(window)), guid_(std::move(guid)), shown_(std::move(shown)) {}
  void AddedToWidget() override {
    views::View::AddedToWidget();
    guard_.Restart();
  }
  void SetCovered(bool covered) {
    for (views::Button* button : buttons_) button->SetEnabled(!covered);
    guard_.SetCovered(covered);
  }
  void Restart() { guard_.Restart(); }

 protected:
  // A button that carries out `command`; `from_warning` as RunDownloadChoice.
  views::MdTextButton* AddChoice(views::View* parent, const std::u16string& label, DownloadCommands::Command command,
                                 bool from_warning) {
    auto* button = parent->AddChildView(std::make_unique<views::MdTextButton>(
        base::BindRepeating(&DownloadChoices::Choose, base::Unretained(this), command, from_warning), label));
    Prepare(button);
    return button;
  }
  void Prepare(views::MdTextButton* button) {
    button->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
    button->SetTextSubpixelRenderingEnabled(false);
    buttons_.push_back(button);
  }
  void Choose(DownloadCommands::Command command, bool from_warning, const ui::Event& event) {
    if (Ignored(event)) return;
    // The command may remove the download, and this view with it.
    Post(base::BindOnce(&RunDownloadChoice, window_, guid_, shown_, command, from_warning));
  }
  // Too soon, or with a floating window over the entry these are in: asked as
  // each press arrives, since such a window moves without a word.
  bool Ignored(const ui::Event& event) { return guard_.Ignores(event) || IsUnderFloatingWindow(parent()); }
  const DownloadFacts& shown() const { return shown_; }
  Window window_;
  const std::string guid_;

 private:
  const DownloadFacts shown_;  // What the buttons answer.
  DownloadChoiceGuard guard_;
  std::vector<raw_ptr<views::Button, VectorExperimental>> buttons_;
};
BEGIN_METADATA(DownloadChoices)
END_METADATA

// The warning's "Learn why …" link, reached with the keyboard like the buttons
// under it: macOS would otherwise need keyboard navigation turned on.
class WarningLink : public views::StyledLabel {
  METADATA_HEADER(WarningLink, views::StyledLabel)
 public:
  void Layout(PassKey) override {
    LayoutSuperclass<views::StyledLabel>(this);
    // The label makes its parts again as it is laid out; a wrapped link's later
    // parts stay out of the keyboard's way.
    for (views::View* part : children()) {
      if (views::IsViewClass<views::LinkFragment>(part) && part->GetFocusBehavior() != FocusBehavior::NEVER)
        part->SetFocusBehavior(FocusBehavior::ALWAYS);
    }
  }
};
BEGIN_METADATA(WarningLink)
END_METADATA

// The row's warning, as Chromium's popup explains it on its warning page.
class DownloadWarningView : public DownloadChoices {
  METADATA_HEADER(DownloadWarningView, DownloadChoices)
 public:
  DownloadWarningView(Window window, const std::string& guid, const std::u16string& name,
                      const DownloadReading& reading, const DownloadRowPlan& plan,
                      base::RepeatingClosure close_list)
      : DownloadChoices(std::move(window), guid, reading.facts), close_list_(std::move(close_list)) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                        gfx::Insets::TLBR(2, 8, 8, 8), 6))
        ->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    GetViewAccessibility().SetName(reading.summary.empty() ? name : reading.summary);
    Paragraph(reading.summary, views::style::STYLE_PRIMARY);
    Paragraph(reading.secondary, views::style::STYLE_SECONDARY);
    if (!reading.link.empty() && reading.link_command) {
      auto* link = AddChildView(std::make_unique<WarningLink>());
      link->SetText(reading.link);
      auto style = views::StyledLabel::RangeStyleInfo::CreateForLink(base::BindRepeating(
          &DownloadWarningView::Choose, base::Unretained(this), *reading.link_command, /*from_warning=*/true));
      link->AddStyleRange(gfx::Range(reading.link_start, reading.link_start + reading.link_length), style);
      link->SetSubpixelRenderingEnabled(false);
      link->SizeToFit(kWarningWidth);
    }
    if (reading.scanning) {
      auto* progress = AddChildView(std::make_unique<views::ProgressBar>());
      progress->SetPreferredHeight(3);
      progress->SetValue(-1.0);
    }
    if (plan.chromium_dialog) {
      auto* open = AddChildView(std::make_unique<views::MdTextButton>(
          base::BindRepeating(&DownloadWarningView::OpenDialog, base::Unretained(this)), u"Open Warning…"));
      Prepare(open);
      open->GetViewAccessibility().SetDescription(name);
    }
    // Chromium's default button first, then the other.
    for (const DownloadChoice& choice : plan.warning) {
      auto* button = AddChoice(this, choice.label, choice.command, /*from_warning=*/true);
      if (choice.prominent) button->SetStyle(ui::ButtonStyle::kProminent);
      if (choice.warning) button->SetEnabledTextColors(kColorDownloadItemTextWarning);
      button->GetViewAccessibility().SetDescription(name);
    }
    if (plan.always_allow) {
      auto* always = AddChildView(std::make_unique<views::MdTextButton>(
          base::BindRepeating(&DownloadWarningView::AlwaysAllow, base::Unretained(this)),
          u"Always allow from this site"));
      Prepare(always);
      always->GetViewAccessibility().SetDescription(name);
    }
  }

 private:
  void Paragraph(const std::u16string& text, int style) {
    if (text.empty()) return;
    auto* label = AddChildView(std::make_unique<views::Label>(text, views::style::CONTEXT_LABEL, style));
    label->SetMultiLine(true);
    label->SetAllowCharacterBreak(true);
    label->SetMaximumWidth(kWarningWidth);
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    label->SetSubpixelRenderingEnabled(false);
  }
  void AlwaysAllow(const ui::Event& event) {
    if (Ignored(event)) return;
    Post(base::BindOnce(&RunAlwaysAllowSite, window_, guid_, shown()));
  }
  void OpenDialog(const ui::Event& event) {
    if (Ignored(event)) return;
    Post(base::BindOnce(
        [](Window window, std::string guid, base::RepeatingClosure close_list) {
          if (close_list) close_list.Run();
          ShowChromiumDownloadWarning(window, guid);
        },
        window_, guid_, close_list_));
  }
  base::RepeatingClosure close_list_;
};
BEGIN_METADATA(DownloadWarningView)
END_METADATA

// The button Chromium's popup puts on the row ("Download anyway", "Delete", "Retry").
class DownloadRowButtonView : public DownloadChoices {
  METADATA_HEADER(DownloadRowButtonView, DownloadChoices)
 public:
  DownloadRowButtonView(Window window, const std::string& guid, const DownloadReading& reading,
                        const DownloadRowPlan& plan)
      : DownloadChoices(std::move(window), guid, reading.facts) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                        gfx::Insets::TLBR(0, kTextColumn, 4, 0)));
    auto* button = AddChoice(this, plan.row_button->label, plan.row_button->command, /*from_warning=*/false);
    button->GetViewAccessibility().SetName(reading.row_button_name);
  }
};
BEGIN_METADATA(DownloadRowButtonView)
END_METADATA

}  // namespace

void RunDownloadChoice(Window window, const std::string& guid, const DownloadFacts& shown,
                       DownloadCommands::Command command, bool from_warning) {
  if (!window) return;
  download::DownloadItem* item = FindListedDownload(window->GetProfile(), guid);
  DownloadBubbleUIController* controller = PopupController(window.get());
  if (!item || !controller || !MayPressDownloadChoice(item, shown, command)) return;
  if (command == DownloadCommands::DEEP_SCAN) {
    DownloadItemWarningData::AddWarningActionEvent(item, DownloadItemWarningData::WarningSurface::BUBBLE_SUBPAGE,
                                                   DownloadItemWarningData::WarningAction::ACCEPT_DEEP_SCAN);
  }
  auto model = DownloadItemModel::Wrap(item, std::make_unique<DownloadUIModel::BubbleStatusTextBuilder>());
  controller->ProcessDownloadButtonPress(model->GetWeakPtr(), command, /*is_main_view=*/!from_warning);
}

void RunAlwaysAllowSite(Window window, const std::string& guid, const DownloadFacts& shown) {
  if (!window || !PopupController(window.get())) return;
  download::DownloadItem* item = FindListedDownload(window->GetProfile(), guid);
  if (!item || !AlwaysAllowDownloadSite(item, shown)) return;
  // The file it was asked about has been checked already: kept as "Download anyway" keeps it.
  RunDownloadChoice(window, guid, shown, DownloadCommands::KEEP, /*from_warning=*/true);
}

void ShowChromiumDownloadWarning(Window window, const std::string& guid) {
  if (!window) return;
  download::DownloadItem* item = FindListedDownload(window->GetProfile(), guid);
  if (!item || !PlanDownloadRow(ReadDownload(item).facts).chromium_dialog) return;
  DownloadBubbleUIController* controller = PopupHolding(window.get(), item);
  if (!controller) {
    BrowserWindowInterface* app = AppWindowOf(window->GetProfile(), item);
    controller = app ? PopupHolding(app, item) : nullptr;
    if (!controller) {
      chrome::ShowDownloads(window.get());
      return;
    }
    app->GetWindow()->Activate();
  }
  controller->GetDownloadDisplayController()->OpenSecuritySubpage(OfflineItemUtils::GetContentIdForDownload(item));
}

void NoteDownloadWarningShownIn(BrowserWindowInterface* window, download::DownloadItem* item) {
  DownloadBubbleUIController* controller = PopupController(window);
  if (!controller) return;
  NoteDownloadWarningShown(item, [controller](const std::string& guid) {
    controller->ScheduleCancelForEphemeralWarning(guid);
  });
}

std::unique_ptr<views::View> CreateDownloadWarning(Window window, const std::string& guid, const std::u16string& name,
                                                   const DownloadReading& reading, const DownloadRowPlan& plan,
                                                   base::RepeatingClosure close_list) {
  return std::make_unique<DownloadWarningView>(std::move(window), guid, name, reading, plan, std::move(close_list));
}

std::unique_ptr<views::View> CreateDownloadRowButton(Window window, const std::string& guid,
                                                     const DownloadReading& reading, const DownloadRowPlan& plan) {
  return std::make_unique<DownloadRowButtonView>(std::move(window), guid, reading, plan);
}

void SetDownloadChoicesCovered(views::View* warning_or_button, bool covered) {
  if (auto* choices = views::AsViewClass<DownloadChoices>(warning_or_button)) choices->SetCovered(covered);
}

void RestartDownloadChoices(views::View* warning_or_button) {
  if (auto* choices = views::AsViewClass<DownloadChoices>(warning_or_button)) choices->Restart();
}

bool IsUnderFloatingWindow(const views::View* view) {
  auto* tracker = PictureInPictureWindowManager::GetInstance()->GetOcclusionTracker();
  const views::Widget* widget = view ? view->GetWidget() : nullptr;
  if (!tracker || !widget) return false;
  gfx::Rect bounds = view->GetVisibleBounds();
  if (bounds.IsEmpty()) return false;
  views::View::ConvertRectToScreen(view, &bounds);
  return tracker->Occludes(widget, bounds);
}

}  // namespace crescent
