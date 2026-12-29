// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_choices_chromium.h"

#include <algorithm>
#include <utility>

#include "base/strings/strcat.h"
#include "base/time/time.h"
#include "chrome/browser/content_settings/host_content_settings_map_factory.h"
#include "chrome/browser/download/bubble/download_bubble_prefs.h"
#include "chrome/browser/download/bubble/download_bubble_update_service.h"
#include "chrome/browser/download/bubble/download_bubble_utils.h"
#include "chrome/browser/download/download_item_model.h"
#include "chrome/browser/download/download_item_warning_data.h"
#include "chrome/browser/download/download_ui_model.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/download/download_bubble_row_view_info.h"
#include "chrome/browser/ui/download/download_bubble_security_view_info.h"
#include "chrome/grit/generated_resources.h"
#include "components/content_settings/core/browser/host_content_settings_map.h"
#include "components/content_settings/core/common/content_settings.h"
#include "components/content_settings/core/common/content_settings_types.h"
#include "components/download/public/common/download_item.h"
#include "content/public/browser/download_item_utils.h"
#include "content/public/browser/download_manager.h"
#include "crescent/download_names.h"
#include "net/base/filename_util.h"
#include "ui/base/l10n/l10n_util.h"

namespace crescent {
namespace {

// How long Chromium's popup lists a download (its update service's
// kShowItemInBubbleDuration, which is private to it).
constexpr base::TimeDelta kChromiumPopupAge = base::Hours(24);

// The words on the popup row's button, and what a screen reader hears
// (DownloadBubbleRowView's main page buttons).
struct RowButtonText {
  int label = 0;
  int name = 0;
};

RowButtonText TextOfRowButton(DownloadCommands::Command command) {
  switch (command) {
    case DownloadCommands::CANCEL:
      return {IDS_DOWNLOAD_LINK_CANCEL, IDS_DOWNLOAD_BUBBLE_CANCEL_MAIN_BUTTON_ACCESSIBILITY};
    case DownloadCommands::DISCARD:
      return {IDS_DOWNLOAD_BUBBLE_DELETE, IDS_DOWNLOAD_BUBBLE_DELETE_MAIN_BUTTON_ACCESSIBILITY};
    case DownloadCommands::KEEP:
      return {IDS_CONFIRM_DOWNLOAD, IDS_DOWNLOAD_BUBBLE_KEEP_MAIN_BUTTON_ACCESSIBILITY};
    case DownloadCommands::DEEP_SCAN:
      return {IDS_DOWNLOAD_BUBBLE_SCAN, IDS_DOWNLOAD_BUBBLE_SCAN_MAIN_BUTTON_ACCESSIBILITY};
    case DownloadCommands::BYPASS_DEEP_SCANNING_AND_OPEN:
      return {IDS_DOWNLOAD_BUBBLE_OPEN_NOW, IDS_DOWNLOAD_BUBBLE_OPEN_NOW_MAIN_BUTTON_ACCESSIBILITY};
    case DownloadCommands::RESUME:
      return {IDS_DOWNLOAD_BUBBLE_RESUME, IDS_DOWNLOAD_BUBBLE_RESUME_MAIN_BUTTON_ACCESSIBILITY};
    case DownloadCommands::REVIEW:
      return {IDS_DOWNLOAD_BUBBLE_REVIEW, IDS_DOWNLOAD_BUBBLE_REVIEW_MAIN_BUTTON_ACCESSIBILITY};
    case DownloadCommands::RETRY:
      return {IDS_DOWNLOAD_BUBBLE_RETRY, IDS_DOWNLOAD_BUBBLE_RETRY_MAIN_BUTTON_ACCESSIBILITY};
    case DownloadCommands::OPEN_WHEN_COMPLETE:
      return {IDS_DOWNLOAD_BUBBLE_OPEN_ANYWAY, IDS_DOWNLOAD_BUBBLE_OPEN_MAIN_BUTTON_ACCESSIBILITY};
    default:
      // Chromium's row has no other button; one it grows is left out here and
      // found by download_choices_smoke.
      return {};
  }
}

DownloadChoice SubpageChoice(const DownloadBubbleSecurityViewInfo::SubpageButton& button) {
  return {.command = button.command,
          .label = button.label,
          .prominent = button.is_prominent,
          .warning = button.text_color.has_value()};
}

// A file held for its connection. Chromium says "Insecure download blocked" and
// "Keep"; the connection is all it found, so the row says that instead.
constexpr char16_t kNotOverHttps[] = u"Not sent over HTTPS";
constexpr char16_t kDownloadAnyway[] = u"Download anyway";

bool HeldForItsConnection(const download::DownloadItem* item) {
  const auto status = item->GetInsecureDownloadStatus();
  return status == download::DownloadItem::InsecureDownloadStatus::WARN ||
         status == download::DownloadItem::InsecureDownloadStatus::BLOCK;
}

// Whether any of the file's addresses is plain HTTP. One with HTTPS throughout
// is held too when the page that linked it has none.
bool SentOverHttp(const download::DownloadItem* item) {
  return std::ranges::any_of(item->GetUrlChain(), [](const GURL& url) { return url.SchemeIs(url::kHttpScheme); });
}

// The site whose setting would let `item` through, if the person may change it:
// not one an organization or an extension has set.
std::optional<url::Origin> SiteToAlwaysAllow(Profile* profile, const download::DownloadItem* item) {
  if (!profile || !HeldForItsConnection(item)) return std::nullopt;
  const auto site = OriginToAlwaysAllow(item->GetRequestInitiator(), item->GetTabUrl(), item->GetUrlChain());
  if (!site) return std::nullopt;
  content_settings::SettingInfo info;
  const ContentSetting setting = HostContentSettingsMapFactory::GetForProfile(profile)->GetContentSetting(
      site->GetURL(), site->GetURL(), ContentSettingsType::MIXEDSCRIPT, &info);
  return setting != CONTENT_SETTING_ALLOW && info.source == content_settings::SettingSource::kUser ? site
                                                                                                    : std::nullopt;
}

}  // namespace

DownloadChoiceGuard::DownloadChoiceGuard() = default;
DownloadChoiceGuard::~DownloadChoiceGuard() = default;

void DownloadChoiceGuard::Restart() {
  protector_.VisibilityChanged(true);
}

void DownloadChoiceGuard::SetCovered(bool covered) {
  if (covered_ == covered) return;
  covered_ = covered;
  if (!covered) Restart();
}

bool DownloadChoiceGuard::Ignores(const ui::Event& event) {
  return covered_ || protector_.IsPossiblyUnintendedInteraction(event, /*allow_key_events=*/false);
}

std::u16string DownloadRowName(download::DownloadItem* item) {
  std::u16string name = item->GetFileNameToReportUser().LossyDisplayName();
  if (name.empty() && item->GetState() != download::DownloadItem::IN_PROGRESS) {
    name = net::GetSuggestedFilename(item->GetURL(), item->GetContentDisposition(), /*referrer_charset=*/std::string(),
                                     item->GetSuggestedFilename(), item->GetMimeType(), /*default_name=*/"download");
  }
  return DownloadDisplayName(name);
}

DownloadReading ReadDownload(download::DownloadItem* item) {
  DownloadReading reading;
  DownloadFacts& facts = reading.facts;
  auto* profile = Profile::FromBrowserContext(content::DownloadItemUtils::GetBrowserContext(item));
  DownloadBubbleRowViewInfo row(
      DownloadItemModel::Wrap(item, std::make_unique<DownloadUIModel::BubbleStatusTextBuilder>()));
  DownloadUIModel* model = row.model();
  const std::u16string name = DownloadRowName(item);

  facts.in_progress = item->GetState() == download::DownloadItem::IN_PROGRESS;
  facts.dangerous = item->IsDangerous();
  facts.insecure = item->IsInsecure();
  facts.danger = item->GetDangerType();
  facts.encrypted_archive = DownloadItemWarningData::IsTopLevelEncryptedArchive(item);
  // The file is known once Chromium has chosen where it goes AND its row can say what it is: a target with no name to show is still "Preparing download…".
  facts.target_known = !item->GetTargetFilePath().empty() && !name.empty();
  facts.offered = profile && download::ShouldShowDownloadBubble(profile) &&
                  DownloadUIModelIsRecent(model, base::Time::Now() - kChromiumPopupAge) &&
                  model->ShouldShowInBubble();
  facts.has_subpage = row.has_subpage();
  facts.main_button_enabled = row.main_button_enabled();
  if (const auto command = row.primary_button_command()) {
    const RowButtonText text = TextOfRowButton(*command);
    if (text.label) {
      facts.row_button = DownloadChoice{.command = *command, .label = l10n_util::GetStringUTF16(text.label)};
      reading.row_button_name = l10n_util::GetStringFUTF16(text.name, name);
      if (*command == DownloadCommands::KEEP && HeldForItsConnection(item)) {
        facts.row_button->label = kDownloadAnyway;
        reading.row_button_name = base::StrCat({kDownloadAnyway, u": ", name});
      }
    }
  }
  DownloadCommands commands(model->GetWeakPtr());
  facts.row_cancel = std::ranges::any_of(row.quick_actions(), [&commands](const DownloadBubbleQuickAction& action) {
    return action.command == DownloadCommands::CANCEL && commands.IsCommandEnabled(action.command);
  });

  reading.status = model->GetStatusText();
  if (HeldForItsConnection(item) && SentOverHttp(item) &&
      reading.status == l10n_util::GetStringUTF16(IDS_DOWNLOAD_BUBBLE_STATUS_WARNING_INSECURE)) {
    reading.status = kNotOverHttps;
  }
  reading.icon = row.icon_override();
  reading.icon_color = row.secondary_color();
  reading.text_color = row.secondary_text_color();
  if (!row.has_subpage()) return reading;
  reading.warning_row_name =
      l10n_util::GetStringFUTF16(IDS_DOWNLOAD_BUBBLE_MAIN_BUTTON_SUBPAGE, name, reading.status);

  DownloadBubbleSecurityViewInfo page;
  page.InitializeForDownload(*model);
  if (page.has_primary_button()) facts.subpage.push_back(SubpageChoice(page.primary_button()));
  if (page.has_secondary_button()) facts.subpage.push_back(SubpageChoice(page.secondary_button()));
  if (HeldForItsConnection(item)) {
    for (DownloadChoice& choice : facts.subpage)
      if (choice.command == DownloadCommands::KEEP) choice.label = kDownloadAnyway;
    // Asked only of a file waiting for nothing else: the site's setting is read.
    facts.can_always_allow = facts.in_progress && !facts.dangerous && SiteToAlwaysAllow(profile, item).has_value();
  }
  reading.summary = page.warning_summary();
  reading.secondary = page.warning_secondary_text();
  reading.scanning = page.has_progress_bar();
  if (const auto& link = page.learn_more_link()) {
    reading.link = link->label_and_link_text;
    reading.link_start = link->linked_range.start_offset;
    reading.link_length = link->linked_range.length;
    reading.link_command = link->linked_range.command;
  }
  return reading;
}

bool MayPressDownloadChoice(download::DownloadItem* item,
                            const DownloadFacts& shown,
                            DownloadCommands::Command command) {
  const DownloadReading reading = ReadDownload(item);
  const DownloadRowPlan plan = PlanDownloadRow(reading.facts);
  const bool link = plan.click == DownloadRowClick::kShowWarning && reading.link_command == command;
  return SameWarning(shown, reading.facts) && (PlanOffers(plan, command) || link);
}

bool AlwaysAllowDownloadSite(download::DownloadItem* item, const DownloadFacts& shown) {
  const DownloadFacts now = ReadDownload(item).facts;
  if (!SameWarning(shown, now) || !PlanDownloadRow(now).always_allow) return false;
  auto* profile = Profile::FromBrowserContext(content::DownloadItemUtils::GetBrowserContext(item));
  const auto site = SiteToAlwaysAllow(profile, item);
  if (!site) return false;
  // As the site's own settings page saves it, where it can be taken back.
  HostContentSettingsMapFactory::GetForProfile(profile)->SetContentSettingDefaultScope(
      site->GetURL(), site->GetURL(), ContentSettingsType::MIXEDSCRIPT, CONTENT_SETTING_ALLOW);
  return true;
}

DownloadEntryState EntryStateOf(download::DownloadItem* item,
                                const DownloadReading& reading,
                                const DownloadRowPlan& plan,
                                const std::u16string& status,
                                bool safe_file,
                                bool expanded) {
  const bool running = item->GetState() == download::DownloadItem::IN_PROGRESS && !plan.held;
  return {.state = item->GetState(),
          .paused = item->IsPaused(),
          .safe_file = safe_file,
          .expanded = expanded,
          .scanning = reading.scanning,
          .name = DownloadRowName(item),
          .status = running ? std::u16string() : status,
          .summary = reading.summary,
          .secondary = reading.secondary,
          .link = reading.link,
          .facts = reading.facts,
          .plan = plan};
}

download::DownloadItem* FindListedDownload(Profile* profile, const std::string& guid) {
  return profile ? profile->GetDownloadManager()->GetDownloadByGuid(guid) : nullptr;
}

bool ChoiceOnlyOnDownloadsPage(Profile* profile) {
  if (!profile) return false;
  content::DownloadManager::DownloadVector items;
  profile->GetDownloadManager()->GetAllDownloads(&items);
  return std::ranges::any_of(items, [](download::DownloadItem* item) {
    // Only a download that waits is read.
    return !item->IsTransient() && item->GetState() == download::DownloadItem::IN_PROGRESS &&
           (item->IsDangerous() || item->IsInsecure()) &&
           PlanDownloadRow(ReadDownload(item).facts).click == DownloadRowClick::kShowDownloadsPage;
  });
}

std::vector<DownloadUIModel::DownloadUIModelPtr> PopupListing(DownloadBubbleUpdateService* service,
                                                              const webapps::AppId* web_app,
                                                              bool partial) {
  std::vector<DownloadUIModel::DownloadUIModelPtr> models;
  if (!service) return models;
  service->GetAllModelsToDisplay(models, web_app, /*force_backfill_download_items=*/true);
  if (partial) std::erase_if(models, [](const auto& model) { return model->WasActionedOn(); });
  return models;
}

PopupDownload ReadPopupDownload(Profile* window_profile, DownloadUIModel* model) {
  download::DownloadItem* item = model->GetDownloadItem();
  // Anything but a download (an offline item) only Chromium's popup shows.
  if (!item) return {.must_be_seen = true};
  const DownloadRowPlan plan = PlanDownloadRow(ReadDownload(item).facts);
  return {.listable = !item->IsTransient() &&
                      content::DownloadItemUtils::GetBrowserContext(item) == window_profile,
          .must_be_seen = plan.held,
          .waits = plan.needs_choice};
}

bool PopupFullListHolds(DownloadBubbleUpdateService* service,
                        const webapps::AppId* web_app,
                        const download::DownloadItem* item) {
  return std::ranges::any_of(PopupListing(service, web_app, /*partial=*/false),
                             [item](const auto& model) { return model->GetDownloadItem() == item; });
}

void NoteDownloadWarningShown(download::DownloadItem* item,
                              base::FunctionRef<void(const std::string& guid)> schedule_cancel) {
  DownloadItemModel model(item);
  if (model.IsDangerous()) {
    DownloadItemWarningData::AddWarningActionEvent(item, DownloadItemWarningData::WarningSurface::BUBBLE_MAINPAGE,
                                                   DownloadItemWarningData::WarningAction::SHOWN);
  }
  if (!model.GetEphemeralWarningUiShownTime().has_value() && model.IsEphemeralWarning()) {
    model.SetEphemeralWarningUiShownTime(base::Time::Now());
    schedule_cancel(item->GetGuid());
  }
}

}  // namespace crescent
