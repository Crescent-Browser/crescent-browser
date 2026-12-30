// Copyright 2026 Crescent Authors. MIT License.
// Compares what Crescent's recent downloads list offers for a download
// (crescent/download_choices.h, read by crescent/download_choices_chromium.cc)
// with Chromium's own download popup model, for every danger type, insecure
// status, state, scanning prompt and the settings that change them: the same
// choices in the same places, nothing Chromium doesn't offer, and nothing
// held ever opened. Chromium's model runs here as in its own unit tests, with
// a mock download in a test Profile.
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/strings/string_number_conversions.h"
#include "base/test/bind.h"
#include "base/test/launcher/unit_test_launcher.h"
#include "base/test/scoped_feature_list.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/test_future.h"
#include "base/test/test_io_thread.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/chrome_content_browser_client.h"
#include "chrome/browser/content_settings/host_content_settings_map_factory.h"
#include "chrome/browser/download/bubble/download_bubble_prefs.h"
#include "chrome/browser/download/bubble/download_bubble_update_service.h"
#include "chrome/browser/download/bubble/download_bubble_utils.h"
#include "chrome/browser/download/download_core_service.h"
#include "chrome/browser/download/download_core_service_factory.h"
#include "chrome/browser/download/download_item_model.h"
#include "chrome/browser/download/download_item_warning_data.h"
#include "chrome/browser/download/download_item_web_app_data.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/download/download_target_determiner.h"
#include "chrome/browser/download/download_target_determiner_delegate.h"
#include "chrome/browser/download/download_ui_model.h"
#include "chrome/browser/download/insecure_download_blocking.h"
#include "chrome/browser/download/offline_item_utils.h"
#include "chrome/browser/safe_browsing/download_protection/download_protection_service.h"
#include "chrome/browser/ui/download/download_bubble_contents_view_info.h"
#include "chrome/browser/ui/download/download_bubble_row_view_info.h"
#include "chrome/browser/ui/download/download_bubble_security_view_info.h"
#include "chrome/common/chrome_content_client.h"
#include "chrome/test/base/chrome_unit_test_suite.h"
#include "chrome/test/base/testing_profile.h"
#include "chrome/utility/chrome_content_utility_client.h"
#include "components/content_settings/core/browser/host_content_settings_map.h"
#include "components/content_settings/core/common/content_settings.h"
#include "components/content_settings/core/common/content_settings_types.h"
#include "components/enterprise/common/proto/connectors.pb.h"
#include "components/enterprise/connectors/core/common.h"
#include "components/download/public/common/download_features.h"
#include "components/download/public/common/download_target_info.h"
#include "components/download/public/common/mock_download_item.h"
#include "components/safe_browsing/content/common/file_type_policies/file_type_policies_test_util.h"
#include "components/safe_browsing/core/common/proto/csd.pb.h"
#include "components/safe_browsing/core/common/safe_browsing_prefs.h"
#include "content/public/browser/download_item_utils.h"
#include "content/public/test/browser_task_environment.h"
#include "content/public/test/mock_download_manager.h"
#include "content/public/test/unittest_test_suite.h"
#include "crescent/download_choices.h"
#include "crescent/download_choices_chromium.h"
#include "crescent/download_count.h"
#include "crescent/download_manager_signal.h"
#include "crescent/safe_browsing_availability.h"
#include "mojo/core/embedder/scoped_ipc_support.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/base/page_transition_types.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "ui/views/metrics.h"
#include "url/gurl.h"
#include "url/origin.h"

#if BUILDFLAG(IS_WIN)
#include "chrome/install_static/test/scoped_install_details.h"
#endif

namespace crescent {
namespace {

using download::DownloadDangerType;
using download::DownloadItem;
using Insecure = download::DownloadItem::InsecureDownloadStatus;
using TailoredVerdict = safe_browsing::ClientDownloadResponse::TailoredVerdict;
using ::testing::NiceMock;
using ::testing::Return;
using ::testing::ReturnRefOfCopy;

// The danger types a download doesn't wait on, as DownloadItem::IsDangerous
// classes them; every other type holds the file (HeldFilesAreNeverOpened
// counts them, so a new type upstream is noticed).
bool ChromiumCallsDangerous(DownloadDangerType type) {
  constexpr DownloadDangerType kNotWaiting[] = {
      download::DOWNLOAD_DANGER_TYPE_NOT_DANGEROUS,         download::DOWNLOAD_DANGER_TYPE_MAYBE_DANGEROUS_CONTENT,
      download::DOWNLOAD_DANGER_TYPE_USER_VALIDATED,        download::DOWNLOAD_DANGER_TYPE_ALLOWLISTED_BY_POLICY,
      download::DOWNLOAD_DANGER_TYPE_ASYNC_SCANNING,        download::DOWNLOAD_DANGER_TYPE_ASYNC_LOCAL_PASSWORD_SCANNING,
      download::DOWNLOAD_DANGER_TYPE_DEEP_SCANNED_SAFE,     download::DOWNLOAD_DANGER_TYPE_DEEP_SCANNED_FAILED};
  return !std::ranges::contains(kNotWaiting, type);
}

// DOWNLOAD_DANGER_TYPE_BLOCKED_UNSUPPORTED_FILETYPE, no longer used.
constexpr int kRetiredDangerType = 18;

struct Scenario {
  DownloadDangerType danger = download::DOWNLOAD_DANGER_TYPE_NOT_DANGEROUS;
  DownloadItem::DownloadState state = DownloadItem::IN_PROGRESS;
  download::DownloadInterruptReason reason = download::DOWNLOAD_INTERRUPT_REASON_NONE;
  Insecure insecure = DownloadItem::SAFE;
  bool encrypted = false;
  bool extension = false;
  bool safe_browsing = true;
  bool verdict = false;
  TailoredVerdict::TailoredVerdictType tailored = TailoredVerdict::VERDICT_TYPE_UNSPECIFIED;
  base::TimeDelta age = base::Seconds(10);
  int id = 1;  // Each download of a list has its own.
  // False: Chromium has not determined the file's name and folder yet ("Preparing download…").
  bool target = true;
  // False: it has a target path, but the name to show is empty (the row reads "Preparing download…" all the same).
  bool displayed_name = true;
  // An organization's rule the file broke, with the rule's own message.
  std::optional<enterprise_connectors::TriggeredRule::Action> rule;

  std::string Describe() const {
    return "danger " + base::NumberToString(danger) + " state " + base::NumberToString(state) + " reason " +
           base::NumberToString(reason) + " insecure " + base::NumberToString(insecure) + " encrypted " +
           base::NumberToString(encrypted) + " extension " + base::NumberToString(extension) + " safe browsing " +
           base::NumberToString(safe_browsing) + " verdict " + base::NumberToString(verdict) + " tailored " +
           base::NumberToString(tailored) + " rule " + base::NumberToString(rule ? *rule : -1);
  }
};

// Chromium's popup, asked on its own: its row and its warning page.
struct Popup {
  bool listed = false;
  bool has_subpage = false;
  bool main_enabled = true;
  std::optional<DownloadCommands::Command> row;
  std::vector<std::tuple<DownloadCommands::Command, std::u16string, bool>> page;

  bool Offers(DownloadCommands::Command command) const {
    if (row == command) return true;
    for (const auto& button : page)
      if (std::get<0>(button) == command) return true;
    return false;
  }
  bool OffersAnything() const { return row || !page.empty(); }
};

class DownloadChoicesTest : public ::testing::Test {
 protected:
  using Item = NiceMock<download::MockDownloadItem>;

  std::unique_ptr<Item> Make(const Scenario& s) {
    safe_browsing::SetSafeBrowsingState(profile_.GetPrefs(),
                                        s.safe_browsing ? safe_browsing::SafeBrowsingState::STANDARD_PROTECTION
                                                        : safe_browsing::SafeBrowsingState::NO_SAFE_BROWSING);
    auto item = std::make_unique<Item>();
    const std::string name = s.extension ? "tool.crx" : "report.dmg";
    const GURL url("http://files.test/" + name);
    const base::FilePath path =
        s.target ? base::FilePath(FILE_PATH_LITERAL("/scratch")).AppendASCII(name) : base::FilePath();
    ON_CALL(*item, GetGuid())
        .WillByDefault(ReturnRefOfCopy(s.id == 1 ? std::string("guid") : "guid" + base::NumberToString(s.id)));
    ON_CALL(*item, GetId()).WillByDefault(Return(s.id));
    ON_CALL(*item, GetURL()).WillByDefault(ReturnRefOfCopy(url));
    ON_CALL(*item, GetOriginalUrl()).WillByDefault(ReturnRefOfCopy(url));
    ON_CALL(*item, GetUrlChain()).WillByDefault(ReturnRefOfCopy(std::vector<GURL>{url}));
    ON_CALL(*item, GetTabUrl()).WillByDefault(ReturnRefOfCopy(GURL()));
    ON_CALL(*item, GetReferrerUrl()).WillByDefault(ReturnRefOfCopy(GURL()));
    ON_CALL(*item, GetRequestInitiator()).WillByDefault(ReturnRefOfCopy(std::optional<url::Origin>()));
    ON_CALL(*item, GetTargetFilePath()).WillByDefault(ReturnRefOfCopy(path));
    ON_CALL(*item, GetFullPath()).WillByDefault(ReturnRefOfCopy(path));
    ON_CALL(*item, GetFileNameToReportUser())
        .WillByDefault(Return(s.target && s.displayed_name ? base::FilePath().AppendASCII(name) : base::FilePath()));
    ON_CALL(*item, GetMimeType())
        .WillByDefault(Return(s.extension ? "application/x-chrome-extension" : "application/octet-stream"));
    ON_CALL(*item, GetHash()).WillByDefault(ReturnRefOfCopy(std::string()));
    ON_CALL(*item, GetState()).WillByDefault(Return(s.state));
    ON_CALL(*item, GetDangerType()).WillByDefault(Return(s.danger));
    ON_CALL(*item, IsDangerous()).WillByDefault(Return(ChromiumCallsDangerous(s.danger)));
    ON_CALL(*item, GetInsecureDownloadStatus()).WillByDefault(Return(s.insecure));
    ON_CALL(*item, IsInsecure())
        .WillByDefault(Return(s.insecure == DownloadItem::WARN || s.insecure == DownloadItem::BLOCK ||
                              s.insecure == DownloadItem::SILENT_BLOCK));
    const bool done = s.state == DownloadItem::COMPLETE || s.state == DownloadItem::CANCELLED;
    ON_CALL(*item, IsDone()).WillByDefault(Return(done));
    ON_CALL(*item, GetLastReason()).WillByDefault(Return(s.reason));
    ON_CALL(*item, CanResume()).WillByDefault(Return(false));
    ON_CALL(*item, IsPaused()).WillByDefault(Return(false));
    ON_CALL(*item, CanOpenDownload())
        .WillByDefault(Return(s.state == DownloadItem::IN_PROGRESS || s.state == DownloadItem::COMPLETE));
    ON_CALL(*item, CanShowInFolder())
        .WillByDefault(Return(s.state == DownloadItem::IN_PROGRESS || s.state == DownloadItem::COMPLETE));
    ON_CALL(*item, GetStartTime()).WillByDefault(Return(base::Time::Now() - s.age));
    ON_CALL(*item, GetEndTime()).WillByDefault(Return(done ? base::Time::Now() : base::Time()));
    ON_CALL(*item, GetTotalBytes()).WillByDefault(Return(100));
    ON_CALL(*item, GetReceivedBytes()).WillByDefault(Return(50));
    ON_CALL(*item, PercentComplete()).WillByDefault(Return(50));
    content::DownloadItemUtils::AttachInfoForTesting(item.get(), &profile_, nullptr);
    if (s.encrypted) DownloadItemWarningData::SetIsTopLevelEncryptedArchive(item.get(), true);
    if (s.verdict || s.tailored != TailoredVerdict::VERDICT_TYPE_UNSPECIFIED) {
      TailoredVerdict tailored;
      tailored.set_tailored_verdict_type(s.tailored);
      safe_browsing::DownloadProtectionService::SetDownloadProtectionData(
          item.get(), "token", safe_browsing::ClientDownloadResponse::DANGEROUS, tailored);
    }
    if (s.rule) {
      enterprise_connectors::ContentAnalysisResponse response;
      auto* result = response.add_results();
      result->set_tag("dlp");
      auto* rule = result->add_triggered_rules();
      rule->set_action(*s.rule);
      rule->mutable_custom_rule_message()->add_message_segments()->set_text("Ask before keeping this file");
      item->SetUserData(enterprise_connectors::ScanResult::kKey,
                        std::make_unique<enterprise_connectors::ScanResult>(enterprise_connectors::FileMetadata(
                            name, "hash", "application/octet-stream", 100, response)));
    }
    return item;
  }

  // Whether Chromium's popup lists the download: its own cache of what it shows,
  // with its own age limit.
  bool ChromiumListsIt(DownloadItem* item) {
    NiceMock<content::MockDownloadManager> manager;
    Hold(manager, &profile_, {item});
    auto service = PopupServiceOf(&profile_, &manager);
    std::vector<DownloadUIModel::DownloadUIModelPtr> models;
    service->GetAllModelsToDisplay(models, /*web_app_id=*/nullptr, /*force_backfill_download_items=*/true);
    const bool listed = !models.empty();
    models.clear();
    service->Shutdown();
    return listed;
  }

  Popup AskChromium(DownloadItem* item) {
    Popup popup;
    popup.listed = download::ShouldShowDownloadBubble(&profile_) && ChromiumListsIt(item);
    DownloadBubbleRowViewInfo row(
        DownloadItemModel::Wrap(item, std::make_unique<DownloadUIModel::BubbleStatusTextBuilder>()));
    popup.has_subpage = row.has_subpage();
    popup.main_enabled = row.main_button_enabled();
    popup.row = row.primary_button_command();
    if (row.has_subpage()) {
      DownloadBubbleSecurityViewInfo page;
      page.InitializeForDownload(*row.model());
      if (page.has_primary_button()) {
        popup.page.emplace_back(page.primary_button().command, page.primary_button().label,
                                page.primary_button().is_prominent);
      }
      if (page.has_secondary_button()) {
        popup.page.emplace_back(page.secondary_button().command, page.secondary_button().label,
                                page.secondary_button().is_prominent);
      }
    }
    return popup;
  }

  // The list offers what the popup offers, where the popup offers it.
  void Compare(const Scenario& s) {
    SCOPED_TRACE(s.Describe());
    ++compared_;
    auto item = Make(s);
    Popup popup = AskChromium(item.get());
    const DownloadReading reading = ReadDownload(item.get());
    const DownloadRowPlan plan = PlanDownloadRow(reading.facts);
    const DownloadMenu menu = PlanDownloadMenu(reading.facts, plan);

    if (popup.listed && popup.OffersAnything()) ++offering_;
    if (popup.listed && popup.has_subpage) ++warnings_;
    EXPECT_EQ(popup.listed, reading.facts.offered);
    const bool dialog = popup.listed && popup.has_subpage && plan.chromium_dialog;
    for (int c = 0; c <= DownloadCommands::kMaxValue; ++c) {
      const auto command = static_cast<DownloadCommands::Command>(c);
      // A warning Chromium's own dialog answers has its buttons there; the
      // row's button stays the row's.
      const bool expected = popup.listed && (popup.row == command || (!dialog && popup.Offers(command)));
      EXPECT_EQ(expected, PlanOffers(plan, command)) << "command " << c;
    }
    if (popup.listed) {
      EXPECT_EQ(popup.row.has_value(), plan.row_button.has_value());
      if (popup.row && plan.row_button) {
        EXPECT_EQ(*popup.row, plan.row_button->command);
        EXPECT_FALSE(plan.row_button->label.empty());
        EXPECT_FALSE(reading.row_button_name.empty());
      }
      EXPECT_EQ(popup.has_subpage, plan.click == DownloadRowClick::kShowWarning);
      if (popup.has_subpage && !dialog) {
        std::vector<std::tuple<DownloadCommands::Command, std::u16string, bool>> shown;
        for (const DownloadChoice& choice : plan.warning)
          shown.emplace_back(choice.command, choice.label, choice.prominent);
        // A file held for its connection is kept with Crescent's words.
        if (s.insecure == DownloadItem::WARN || s.insecure == DownloadItem::BLOCK) {
          for (auto& [command, label, prominent] : popup.page)
            if (command == DownloadCommands::KEEP) label = u"Download anyway";
        }
        EXPECT_EQ(popup.page, shown);
      }
      if (dialog) {
        EXPECT_TRUE(plan.warning.empty());
        EXPECT_FALSE(popup.page.empty()) << "a dialog for a warning without buttons";
      }
    } else {
      EXPECT_FALSE(plan.row_button);
      EXPECT_TRUE(plan.warning.empty());
      EXPECT_FALSE(plan.chromium_dialog);
      EXPECT_FALSE(plan.needs_choice);
      EXPECT_NE(plan.click, DownloadRowClick::kShowWarning);
    }

    // Held: whatever Chromium warns about or won't act on by a click.
    const bool held = item->IsDangerous() || item->IsInsecure() || popup.has_subpage || !popup.main_enabled;
    EXPECT_EQ(held, plan.held);
    EXPECT_EQ(!held, MayOpenFromList(plan));
    if (held) {
      EXPECT_NE(plan.click, DownloadRowClick::kOpen);
      EXPECT_FALSE(menu.open);
      EXPECT_FALSE(menu.reveal);
      EXPECT_FALSE(menu.pause_or_resume);
      EXPECT_EQ(PlanOffers(plan, DownloadCommands::DISCARD), menu.discard);
    } else {
      EXPECT_EQ(plan.click, DownloadRowClick::kOpen);
      EXPECT_TRUE(menu.open);
      EXPECT_FALSE(menu.discard);
    }
    EXPECT_EQ(popup.listed && s.state == DownloadItem::IN_PROGRESS && (item->IsDangerous() || item->IsInsecure()) &&
                  popup.OffersAnything(),
              plan.needs_choice);
    if (plan.needs_choice) EXPECT_FALSE(reading.status.empty());
  }

  // A download manager holding `items`, and no others. It and they stay until
  // after the test Profile, whose services watch them.
  content::MockDownloadManager* ManagerOf(Profile* profile, std::vector<download::DownloadItem*> items) {
    managers_.push_back(std::make_unique<NiceMock<content::MockDownloadManager>>());
    Hold(*managers_.back(), profile, std::move(items));
    return managers_.back().get();
  }
  static void Hold(content::MockDownloadManager& manager, Profile* profile,
                   std::vector<download::DownloadItem*> items) {
    ON_CALL(manager, GetBrowserContext()).WillByDefault(Return(profile));
    ON_CALL(manager, IsManagerInitialized()).WillByDefault(Return(true));
    ON_CALL(manager, GetAllDownloads(testing::_))
        .WillByDefault([items](content::DownloadManager::DownloadVector* all) {
          all->insert(all->end(), items.begin(), items.end());
        });
    ON_CALL(manager, GetDownloadByGuid(testing::_))
        .WillByDefault([items](const std::string& guid) -> download::DownloadItem* {
          for (download::DownloadItem* item : items)
            if (item->GetGuid() == guid) return item;
          return nullptr;
        });
  }
  // A download the test Profile's services may keep watching; `new_one` as one
  // just started, which Chromium's short list holds.
  Item* Keep(std::unique_ptr<Item> item, bool new_one = true) {
    kept_.push_back(std::move(item));
    if (new_one) DownloadItemModel(kept_.back().get()).SetActionedOn(false);
    return kept_.back().get();
  }

  // Chromium's popup cache for `profile`, over `manager`'s downloads. The
  // download history stays unloaded (`deferred_history_`).
  static std::unique_ptr<DownloadBubbleUpdateService> PopupServiceOf(Profile* profile,
                                                                    content::DownloadManager* manager) {
    auto service = std::make_unique<DownloadBubbleUpdateService>(profile);
    service->Initialize(manager);
    return service;
  }

  base::test::ScopedFeatureList deferred_history_{download::features::kDeferredDownloadHistoryLoading};
  content::BrowserTaskEnvironment task_environment_;
  std::vector<std::unique_ptr<Item>> kept_;
  std::vector<std::unique_ptr<NiceMock<content::MockDownloadManager>>> managers_;
  TestingProfile profile_;
  int compared_ = 0;
  int offering_ = 0;  // States whose popup offers a choice,
  int warnings_ = 0;  // and has a warning page.
};

TEST_F(DownloadChoicesTest, EveryStateMatchesChromiumsPopup) {
  const struct {
    DownloadItem::DownloadState state;
    download::DownloadInterruptReason reason;
  } states[] = {
      {DownloadItem::IN_PROGRESS, download::DOWNLOAD_INTERRUPT_REASON_NONE},
      {DownloadItem::COMPLETE, download::DOWNLOAD_INTERRUPT_REASON_NONE},
      {DownloadItem::INTERRUPTED, download::DOWNLOAD_INTERRUPT_REASON_NETWORK_FAILED},
      {DownloadItem::INTERRUPTED, download::DOWNLOAD_INTERRUPT_REASON_FILE_BLOCKED},
      {DownloadItem::CANCELLED, download::DOWNLOAD_INTERRUPT_REASON_USER_CANCELED},
  };
  const Insecure insecure[] = {DownloadItem::UNKNOWN, DownloadItem::SAFE,  DownloadItem::VALIDATED,
                               DownloadItem::WARN,    DownloadItem::BLOCK, DownloadItem::SILENT_BLOCK};
  int types = 0;
  for (int danger = 0; danger < download::DOWNLOAD_DANGER_TYPE_MAX; ++danger) {
    // A retired value: no download has it, and Chromium's model refuses it.
    if (danger == kRetiredDangerType) continue;
    ++types;
    for (const auto& state : states) {
      for (const Insecure status : insecure) {
        for (const bool safe_browsing : {true, false}) {
          for (const bool encrypted : {false, true}) {
            Compare({.danger = static_cast<DownloadDangerType>(danger),
                     .state = state.state,
                     .reason = state.reason,
                     .insecure = status,
                     .encrypted = encrypted,
                     .safe_browsing = safe_browsing});
          }
        }
      }
    }
  }
  EXPECT_EQ(types, 25);
  EXPECT_EQ(compared_, 25 * 5 * 6 * 2 * 2);
  // The comparison is not of empty answers.
  EXPECT_GT(offering_, compared_ / 5);
  EXPECT_GT(warnings_, compared_ / 5);
  printf("DOWNLOAD_CHOICES compared %d states with Chromium's popup (expected %d): %d offer a choice, %d have a warning\n",
         compared_, 25 * 5 * 6 * 2 * 2, offering_, warnings_);
}

// The popup lists a download for a day: its own limit, which the list's rows
// keep to.
TEST_F(DownloadChoicesTest, ChoicesLastAsLongAsChromiumsPopupListsThem) {
  for (const base::TimeDelta age : {base::TimeDelta(base::Hours(23) + base::Minutes(59)),
                                    base::TimeDelta(base::Hours(24) + base::Minutes(1))})
    Compare({.danger = download::DOWNLOAD_DANGER_TYPE_UNCOMMON_CONTENT, .age = age});
  EXPECT_EQ(compared_, 2);
  EXPECT_EQ(offering_, 1);  // Only the one under a day old.
}

// An organization's warnings and blocks: where Chromium asks for a Review, so
// does the row, and nothing else is offered in its place.
TEST_F(DownloadChoicesTest, EnterpriseReviewsMatchChromiumsPopup) {
  using enterprise_connectors::TriggeredRule;
  const struct {
    DownloadDangerType danger;
    TriggeredRule::Action rule;
    DownloadItem::DownloadState state;
    download::DownloadInterruptReason reason;
  } cases[] = {
      {download::DOWNLOAD_DANGER_TYPE_SENSITIVE_CONTENT_WARNING, TriggeredRule::WARN, DownloadItem::IN_PROGRESS,
       download::DOWNLOAD_INTERRUPT_REASON_NONE},
      {download::DOWNLOAD_DANGER_TYPE_SENSITIVE_CONTENT_BLOCK, TriggeredRule::BLOCK, DownloadItem::IN_PROGRESS,
       download::DOWNLOAD_INTERRUPT_REASON_NONE},
      {download::DOWNLOAD_DANGER_TYPE_SENSITIVE_CONTENT_BLOCK, TriggeredRule::BLOCK, DownloadItem::INTERRUPTED,
       download::DOWNLOAD_INTERRUPT_REASON_FILE_BLOCKED},
  };
  int reviews = 0;
  for (const auto& c : cases) {
    for (const bool safe_browsing : {true, false}) {
      const Scenario s{.danger = c.danger, .state = c.state, .reason = c.reason, .safe_browsing = safe_browsing,
                       .rule = c.rule};
      Compare(s);
      auto item = Make(s);
      const DownloadRowPlan plan = PlanDownloadRow(ReadDownload(item.get()).facts);
      if (PlanOffers(plan, DownloadCommands::REVIEW)) {
        ++reviews;
        EXPECT_TRUE(plan.held);
        EXPECT_FALSE(MayOpenFromList(plan));
        EXPECT_FALSE(PlanOffers(plan, DownloadCommands::KEEP));
        EXPECT_TRUE(MayPressDownloadChoice(item.get(), ReadDownload(item.get()).facts, DownloadCommands::REVIEW));
      }
    }
  }
  EXPECT_EQ(compared_, 6);
  EXPECT_GT(reviews, 0);
  printf("DOWNLOAD_CHOICES compared %d enterprise states with Chromium's popup (expected 6): %d offer Review\n",
         compared_, reviews);
}

// The cases whose warning depends on more than the danger type: extensions,
// a Safe Browsing verdict, and the tailored warnings.
TEST_F(DownloadChoicesTest, VerdictsAndExtensionsMatchChromiumsPopup) {
  for (const auto state : {DownloadItem::IN_PROGRESS, DownloadItem::COMPLETE}) {
    for (const bool safe_browsing : {true, false}) {
      for (const bool extension : {false, true}) {
        for (const bool verdict : {false, true}) {
          Compare({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE,
                   .state = state,
                   .extension = extension,
                   .safe_browsing = safe_browsing,
                   .verdict = verdict});
        }
      }
      Compare({.danger = download::DOWNLOAD_DANGER_TYPE_UNCOMMON_CONTENT,
               .state = state,
               .safe_browsing = safe_browsing,
               .tailored = TailoredVerdict::SUSPICIOUS_ARCHIVE});
      Compare({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_ACCOUNT_COMPROMISE,
               .state = state,
               .safe_browsing = safe_browsing,
               .tailored = TailoredVerdict::COOKIE_THEFT});
      Compare({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_CONTENT,
               .state = state,
               .safe_browsing = safe_browsing,
               .tailored = TailoredVerdict::COOKIE_THEFT});
    }
  }
  EXPECT_EQ(compared_, 2 * 2 * (4 + 3));
  printf("DOWNLOAD_CHOICES compared %d verdict states with Chromium's popup (expected %d)\n", compared_, 28);
}

using Commands = std::vector<DownloadCommands::Command>;
Commands WarningCommands(const DownloadRowPlan& plan) {
  Commands commands;
  for (const DownloadChoice& choice : plan.warning) commands.push_back(choice.command);
  return commands;
}

// What each warning offers, written out, so a change in what Chromium offers
// is seen and not only followed.
TEST_F(DownloadChoicesTest, TheChoicesOfEachWarning) {
  const struct {
    DownloadDangerType danger;
    std::optional<DownloadCommands::Command> row;
    Commands warning;
  } cases[] = {
      {download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE, std::nullopt, {DownloadCommands::DISCARD, DownloadCommands::KEEP}},
      {download::DOWNLOAD_DANGER_TYPE_UNCOMMON_CONTENT, std::nullopt, {DownloadCommands::DISCARD, DownloadCommands::KEEP}},
      {download::DOWNLOAD_DANGER_TYPE_DANGEROUS_CONTENT, std::nullopt, {DownloadCommands::DISCARD}},
      {download::DOWNLOAD_DANGER_TYPE_DANGEROUS_HOST, std::nullopt, {DownloadCommands::DISCARD}},
      {download::DOWNLOAD_DANGER_TYPE_DANGEROUS_URL, std::nullopt, {DownloadCommands::DISCARD}},
      {download::DOWNLOAD_DANGER_TYPE_DANGEROUS_ACCOUNT_COMPROMISE, std::nullopt, {DownloadCommands::DISCARD}},
      {download::DOWNLOAD_DANGER_TYPE_POTENTIALLY_UNWANTED, std::nullopt, {DownloadCommands::DISCARD}},
      {download::DOWNLOAD_DANGER_TYPE_SENSITIVE_CONTENT_WARNING, DownloadCommands::DISCARD,
       {DownloadCommands::DISCARD, DownloadCommands::KEEP}},
      {download::DOWNLOAD_DANGER_TYPE_PROMPT_FOR_SCANNING, std::nullopt,
       {DownloadCommands::DEEP_SCAN, DownloadCommands::BYPASS_DEEP_SCANNING}},
      {download::DOWNLOAD_DANGER_TYPE_ASYNC_SCANNING, std::nullopt,
       {DownloadCommands::DISCARD, DownloadCommands::CANCEL_DEEP_SCAN}},
  };
  for (const auto& expected : cases) {
    SCOPED_TRACE(testing::Message() << "danger " << expected.danger);
    auto item = Make({.danger = expected.danger});
    const DownloadRowPlan plan = PlanDownloadRow(ReadDownload(item.get()).facts);
    EXPECT_EQ(plan.row_button ? std::make_optional(plan.row_button->command) : std::nullopt, expected.row);
    EXPECT_EQ(WarningCommands(plan), expected.warning);
    EXPECT_FALSE(plan.chromium_dialog);
    ++compared_;
  }
  // Sent without encryption: Keep on the row, and in the warning, even for a
  // file also reported as malicious (Chromium asks about that next).
  for (const auto status : {DownloadItem::WARN, DownloadItem::BLOCK}) {
    for (const auto danger : {download::DOWNLOAD_DANGER_TYPE_NOT_DANGEROUS,
                              download::DOWNLOAD_DANGER_TYPE_DANGEROUS_CONTENT}) {
      auto item = Make({.danger = danger, .insecure = status});
      const DownloadRowPlan plan = PlanDownloadRow(ReadDownload(item.get()).facts);
      ASSERT_TRUE(plan.row_button);
      EXPECT_EQ(plan.row_button->command, DownloadCommands::KEEP);
      EXPECT_EQ(WarningCommands(plan), (Commands{DownloadCommands::DISCARD, DownloadCommands::KEEP}));
      EXPECT_TRUE(plan.needs_choice);
      ++compared_;
    }
  }
  // The password cases open Chromium's own dialog: no button of theirs is on
  // the row.
  for (const Scenario& s :
       {Scenario{.danger = download::DOWNLOAD_DANGER_TYPE_PROMPT_FOR_SCANNING, .encrypted = true},
        Scenario{.danger = download::DOWNLOAD_DANGER_TYPE_PROMPT_FOR_LOCAL_PASSWORD_SCANNING},
        Scenario{.danger = download::DOWNLOAD_DANGER_TYPE_ASYNC_LOCAL_PASSWORD_SCANNING}}) {
    SCOPED_TRACE(s.Describe());
    auto item = Make(s);
    const DownloadRowPlan plan = PlanDownloadRow(ReadDownload(item.get()).facts);
    EXPECT_TRUE(plan.chromium_dialog);
    EXPECT_TRUE(plan.warning.empty());
    EXPECT_EQ(plan.click, DownloadRowClick::kShowWarning);
    ++compared_;
  }
  // Blocked downloads explain themselves and offer nothing.
  for (const auto danger : {download::DOWNLOAD_DANGER_TYPE_BLOCKED_PASSWORD_PROTECTED,
                            download::DOWNLOAD_DANGER_TYPE_BLOCKED_TOO_LARGE,
                            download::DOWNLOAD_DANGER_TYPE_SENSITIVE_CONTENT_BLOCK}) {
    auto item = Make({.danger = danger,
                      .state = DownloadItem::INTERRUPTED,
                      .reason = download::DOWNLOAD_INTERRUPT_REASON_FILE_BLOCKED});
    const DownloadReading reading = ReadDownload(item.get());
    const DownloadRowPlan plan = PlanDownloadRow(reading.facts);
    EXPECT_FALSE(plan.row_button);
    EXPECT_TRUE(plan.warning.empty());
    EXPECT_FALSE(reading.summary.empty());
    EXPECT_FALSE(plan.needs_choice);
    EXPECT_FALSE(MayOpenFromList(plan));
    ++compared_;
  }
  EXPECT_EQ(compared_, 10 + 4 + 3 + 3);
  printf("DOWNLOAD_CHOICES checked %d written warnings (expected %d)\n", compared_, 20);
}

// A held file is never opened, revealed or set to open from the list: an
// unfinished download opened this way would open by itself once kept.
TEST_F(DownloadChoicesTest, HeldFilesAreNeverOpened) {
  int held = 0;
  for (int danger = 0; danger < download::DOWNLOAD_DANGER_TYPE_MAX; ++danger) {
    const auto type = static_cast<DownloadDangerType>(danger);
    if (danger == kRetiredDangerType || !ChromiumCallsDangerous(type)) continue;
    for (const base::TimeDelta age : {base::TimeDelta(base::Seconds(10)), base::TimeDelta(base::Days(2))}) {
      auto item = Make({.danger = type, .age = age});
      const DownloadReading reading = ReadDownload(item.get());
      const DownloadRowPlan plan = PlanDownloadRow(reading.facts);
      EXPECT_FALSE(MayOpenFromList(plan)) << danger;
      EXPECT_NE(plan.click, DownloadRowClick::kOpen) << danger;
      EXPECT_FALSE(PlanDownloadMenu(reading.facts, plan).open) << danger;
      ++held;
    }
  }
  EXPECT_EQ(held, 17 * 2);
  // An ordinary download under way still can be set to open when it arrives,
  // as in Chromium.
  auto item = Make({});
  const DownloadRowPlan plan = PlanDownloadRow(ReadDownload(item.get()).facts);
  EXPECT_TRUE(MayOpenFromList(plan));
  EXPECT_EQ(plan.click, DownloadRowClick::kOpen);
  EXPECT_TRUE(plan.cancel);
}

// A download whose file Chromium has not named yet ("Preparing download…") is not in its popup (it waits until
// the target path is determined). The row for it must not be clicked into "open when it arrives": that toggle is
// kept by the download and would open a file of a type nobody has seen yet, with no safety check behind it.
TEST_F(DownloadChoicesTest, ADownloadWithoutATargetIsNeverSetToOpen) {
  auto item = Make({.target = false});
  const DownloadReading reading = ReadDownload(item.get());
  EXPECT_FALSE(reading.facts.offered);  // Chromium's popup does not list it yet.
  const DownloadRowPlan plan = PlanDownloadRow(reading.facts);
  EXPECT_NE(plan.click, DownloadRowClick::kOpen);
  EXPECT_FALSE(MayOpenFromList(plan));
  const DownloadMenu menu = PlanDownloadMenu(reading.facts, plan);
  EXPECT_FALSE(menu.open);
  EXPECT_FALSE(menu.reveal);
  // It can still be cancelled while it prepares.
  EXPECT_TRUE(menu.cancel);
  // A target path with no name to show is the same: the row says "Preparing download…", so it opens nothing either.
  auto unnamed = Make({.displayed_name = false});
  const DownloadReading unnamed_reading = ReadDownload(unnamed.get());
  EXPECT_TRUE(DownloadRowName(unnamed.get()).empty());
  const DownloadRowPlan unnamed_plan = PlanDownloadRow(unnamed_reading.facts);
  EXPECT_NE(unnamed_plan.click, DownloadRowClick::kOpen);
  EXPECT_FALSE(MayOpenFromList(unnamed_plan));
  EXPECT_FALSE(PlanDownloadMenu(unnamed_reading.facts, unnamed_plan).open);
  EXPECT_FALSE(PlanDownloadMenu(unnamed_reading.facts, unnamed_plan).reveal);
  // Once the target is known it is the ordinary download again.
  auto named = Make({});
  const DownloadRowPlan ready = PlanDownloadRow(ReadDownload(named.get()).facts);
  EXPECT_EQ(ready.click, DownloadRowClick::kOpen);
  EXPECT_TRUE(MayOpenFromList(ready));
  // A finished download is not "preparing": its row opens it, as before.
  auto done = Make({.state = DownloadItem::COMPLETE});
  EXPECT_EQ(PlanDownloadRow(ReadDownload(done.get()).facts).click, DownloadRowClick::kOpen);
}

// A row is drawn up to a refresh behind its download (the list rebuilds 200 ms after a change). A click on a
// warning row, read again against the download as it is now, opened a file another window had kept meanwhile.
TEST_F(DownloadChoicesTest, AClickNeverDoesWhatTheRowDidNotShow) {
  auto warned = Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE});
  const DownloadRowPlan shown = PlanDownloadRow(ReadDownload(warned.get()).facts);
  ASSERT_EQ(shown.click, DownloadRowClick::kShowWarning);
  // The same download once kept and finished: an ordinary file.
  auto kept = Make({.state = DownloadItem::COMPLETE});
  const DownloadRowPlan now = PlanDownloadRow(ReadDownload(kept.get()).facts);
  // Read again, as the click handler did before, the press would open it.
  EXPECT_EQ(now.click, DownloadRowClick::kOpen);
  EXPECT_TRUE(MayOpenFromList(now));
  // Carried with the press, the shown action decides: it changed, so nothing is done.
  EXPECT_EQ(ClickToRun(shown.click, now.click), DownloadRowClick::kNothing);
  // A row that still shows what the download asks for is clicked as ever.
  EXPECT_EQ(ClickToRun(shown.click, shown.click), DownloadRowClick::kShowWarning);
  EXPECT_EQ(ClickToRun(now.click, now.click), DownloadRowClick::kOpen);
  // Only an unchanged action runs, for every pair.
  const DownloadRowClick all[] = {DownloadRowClick::kOpen, DownloadRowClick::kShowWarning,
                                  DownloadRowClick::kShowDownloadsPage, DownloadRowClick::kNothing};
  int pairs = 0;
  for (const DownloadRowClick a : all) {
    for (const DownloadRowClick b : all) {
      EXPECT_EQ(ClickToRun(a, b), a == b ? b : DownloadRowClick::kNothing);
      ++pairs;
    }
  }
  EXPECT_EQ(pairs, 16);
  // And the other way round: a row that showed "open" is not turned into a warning's toggle either.
  EXPECT_EQ(ClickToRun(DownloadRowClick::kOpen, DownloadRowClick::kShowWarning), DownloadRowClick::kNothing);
}

// Chromium starts a warning's five-minute clock (and an hour's cancel) when its row is on screen. A Downloads
// button keeps the popup shut but shows nothing of the warning, so it starts no clock.
// ... and, in a list that scrolls, only for a row inside the viewport: one below the fold starts nothing until it is scrolled to.
TEST_F(DownloadChoicesTest, AWarningBelowTheFoldStartsNoClock) {
  EXPECT_TRUE(WarningClockStarts(/*held=*/true, /*offered=*/true, /*visible_height=*/40));
  EXPECT_TRUE(WarningClockStarts(true, true, 1));  // partly in view
  EXPECT_FALSE(WarningClockStarts(true, true, 0));  // scrolled out of the viewport
  EXPECT_FALSE(WarningClockStarts(true, true, -5));
  EXPECT_FALSE(WarningClockStarts(false, true, 40));  // nothing waits for a choice
  EXPECT_FALSE(WarningClockStarts(true, false, 40));  // Chromium's popup would not list it
  // On a real download: a held, offered warning's facts, with its row above and below the fold.
  auto item = Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE});
  const DownloadReading reading = ReadDownload(item.get());
  const DownloadRowPlan plan = PlanDownloadRow(reading.facts);
  EXPECT_TRUE(WarningClockStarts(plan.held, reading.facts.offered, 56));
  EXPECT_FALSE(WarningClockStarts(plan.held, reading.facts.offered, 0));
}

TEST_F(DownloadChoicesTest, TheWarningClockStartsWhereTheRowIsInFront) {
  const PopupDownload warning{.listable = true, .must_be_seen = true, .waits = true};
  const DownloadListSurfaces button{.on_screen = true, .button = true};
  EXPECT_TRUE(ListStandsInForPopup(warning, button));  // the popup stays shut ...
  EXPECT_FALSE(WarningRowShown(button));                // ... and the clock is not started.
  EXPECT_FALSE(WarningRowShown({.on_screen = true, .corner = true}));
  EXPECT_FALSE(WarningRowShown({.on_screen = true, .button = true, .corner = true}));
  EXPECT_TRUE(WarningRowShown({.on_screen = true, .button = true, .list_open = true}));
  EXPECT_TRUE(WarningRowShown({.on_screen = true, .library = true}));
  // A window that is not on screen shows nothing, whatever it holds open.
  EXPECT_FALSE(WarningRowShown({.on_screen = false, .button = true, .list_open = true, .library = true}));
}

TEST_F(DownloadChoicesTest, DownloadsOlderThanADayOfferNothing) {
  auto item = Make({.danger = download::DOWNLOAD_DANGER_TYPE_UNCOMMON_CONTENT, .age = base::Hours(25)});
  const DownloadReading reading = ReadDownload(item.get());
  EXPECT_FALSE(reading.facts.offered);
  const DownloadRowPlan plan = PlanDownloadRow(reading.facts);
  EXPECT_TRUE(plan.held);
  EXPECT_FALSE(plan.needs_choice);
  EXPECT_TRUE(plan.warning.empty());
  EXPECT_TRUE(PlanDownloadMenu(reading.facts, plan).cancel);
}

// Showing a warning starts Chromium's clock: five minutes in the popup (here,
// in the list), cancelled after an hour.
TEST_F(DownloadChoicesTest, ShowingAWarningStartsChromiumsClock) {
  auto item = Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE});
  EXPECT_TRUE(PlanDownloadRow(ReadDownload(item.get()).facts).needs_choice);
  int scheduled = 0;
  const auto schedule = [&scheduled](const std::string& guid) {
    EXPECT_EQ(guid, "guid");
    ++scheduled;
  };
  NoteDownloadWarningShown(item.get(), schedule);
  NoteDownloadWarningShown(item.get(), schedule);
  EXPECT_EQ(scheduled, 1);
  DownloadItemModel model(item.get());
  ASSERT_TRUE(model.GetEphemeralWarningUiShownTime());
  EXPECT_TRUE(PlanDownloadRow(ReadDownload(item.get()).facts).needs_choice);
  model.SetEphemeralWarningUiShownTime(base::Time::Now() - base::Minutes(6));
  const DownloadRowPlan expired = PlanDownloadRow(ReadDownload(item.get()).facts);
  EXPECT_FALSE(expired.needs_choice);
  EXPECT_TRUE(expired.warning.empty());
  EXPECT_FALSE(MayOpenFromList(expired));
  // A safe download starts no clock.
  auto safe = Make({});
  NoteDownloadWarningShown(safe.get(), schedule);
  EXPECT_EQ(scheduled, 1);
}

// A warning nobody answered leaves Chromium's popup, and its choice stays on
// Chromium's Downloads page: the row leads there, and so does All Downloads,
// since the Library draws the row without a choice.
TEST_F(DownloadChoicesTest, AnExpiredWarningLeadsToTheDownloadsPage) {
  auto item = Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE});
  auto manager = std::make_unique<NiceMock<content::MockDownloadManager>>();
  ON_CALL(*manager, GetAllDownloads(testing::_))
      .WillByDefault([&item](content::DownloadManager::DownloadVector* items) { items->push_back(item.get()); });
  profile_.SetDownloadManagerForTesting(std::move(manager));
  EXPECT_EQ(PlanDownloadRow(ReadDownload(item.get()).facts).click, DownloadRowClick::kShowWarning);
  EXPECT_FALSE(ChoiceOnlyOnDownloadsPage(&profile_));
  DownloadItemModel(item.get()).SetEphemeralWarningUiShownTime(base::Time::Now() - base::Minutes(6));
  const DownloadRowPlan expired = PlanDownloadRow(ReadDownload(item.get()).facts);
  EXPECT_TRUE(expired.held);
  EXPECT_FALSE(expired.needs_choice);
  EXPECT_FALSE(expired.row_button);
  EXPECT_TRUE(expired.warning.empty());
  EXPECT_EQ(expired.click, DownloadRowClick::kShowDownloadsPage);
  EXPECT_TRUE(ChoiceOnlyOnDownloadsPage(&profile_));
  // One older than a day waits there too.
  auto old = Make({.danger = download::DOWNLOAD_DANGER_TYPE_UNCOMMON_CONTENT, .age = base::Hours(25)});
  EXPECT_EQ(PlanDownloadRow(ReadDownload(old.get()).facts).click, DownloadRowClick::kShowDownloadsPage);
  // With nothing left to choose, a row leads nowhere or opens its file.
  auto blocked = Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_CONTENT,
                       .state = DownloadItem::INTERRUPTED,
                       .reason = download::DOWNLOAD_INTERRUPT_REASON_FILE_BLOCKED,
                       .age = base::Hours(25)});
  EXPECT_EQ(PlanDownloadRow(ReadDownload(blocked.get()).facts).click, DownloadRowClick::kNothing);
  auto safe = Make({.state = DownloadItem::COMPLETE, .age = base::Hours(25)});
  EXPECT_EQ(PlanDownloadRow(ReadDownload(safe.get()).facts).click, DownloadRowClick::kOpen);
}

// Which site "Always allow from this site" is about, and when it isn't offered.
TEST_F(DownloadChoicesTest, TheSiteToAlwaysAllow) {
  const GURL page("http://100.95.17.44:47330/list"), file("http://100.95.17.44:47330/a.blend"), none;
  const auto site = url::Origin::Create(page);
  EXPECT_EQ(OriginToAlwaysAllow(site, none, {file}), site);
  // Typed into the command bar: the tab's address stands for the page.
  EXPECT_EQ(OriginToAlwaysAllow(std::nullopt, page, {file}), site);
  EXPECT_EQ(OriginToAlwaysAllow(site, none, {page, file}), site);
  // The page comes before the tab, as in Chromium's check.
  EXPECT_FALSE(OriginToAlwaysAllow(url::Origin::Create(GURL("http://other.test/")), page, {file}));
  // A page with HTTPS: the setting would let it run scripts without it.
  EXPECT_FALSE(OriginToAlwaysAllow(url::Origin::Create(GURL("https://100.95.17.44:47330/")), page, {file}));
  // A file from, or by way of, somewhere else: another host, port or scheme.
  for (const char* other : {"http://other.test/a.blend", "http://100.95.17.44:8080/a.blend",
                            "https://100.95.17.44:47330/a.blend", "data:text/plain,a"}) {
    EXPECT_FALSE(OriginToAlwaysAllow(site, none, {GURL(other)})) << other;
    EXPECT_FALSE(OriginToAlwaysAllow(site, none, {GURL(other), file})) << other;
  }
  EXPECT_FALSE(OriginToAlwaysAllow(site, none, {}));
  EXPECT_FALSE(OriginToAlwaysAllow(std::nullopt, none, {file}));
  EXPECT_FALSE(OriginToAlwaysAllow(url::Origin(), page, {file}));
}

// A file held for its connection: what its row says, and what "Always allow
// from this site" saves.
TEST_F(DownloadChoicesTest, AFileSentWithoutHttpsAndItsSite) {
  const GURL page("http://files.test/");
  const auto held = [&](Scenario s) {
    if (s.insecure == DownloadItem::SAFE) s.insecure = DownloadItem::BLOCK;
    auto item = Make(s);
    ON_CALL(*item, GetTabUrl()).WillByDefault(ReturnRefOfCopy(page));
    return item;
  };
  auto item = held({});
  const DownloadReading reading = ReadDownload(item.get());
  const DownloadRowPlan plan = PlanDownloadRow(reading.facts);
  EXPECT_EQ(reading.status, u"Not sent over HTTPS");
  ASSERT_TRUE(plan.row_button);
  EXPECT_EQ(plan.row_button->label, u"Download anyway");
  EXPECT_EQ(reading.row_button_name, u"Download anyway: report.dmg");
  EXPECT_TRUE(plan.always_allow);
  EXPECT_TRUE(plan.needs_choice);

  // Not for a file with a warning of its own, one no longer waiting or listed,
  // or one that came with HTTPS.
  for (const Scenario& s : {Scenario{.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_CONTENT},
                            Scenario{.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE},
                            Scenario{.state = DownloadItem::COMPLETE}, Scenario{.age = base::Hours(25)}}) {
    SCOPED_TRACE(s.Describe());
    auto other = held(s);
    const DownloadFacts facts = ReadDownload(other.get()).facts;
    EXPECT_FALSE(PlanDownloadRow(facts).always_allow);
    EXPECT_FALSE(AlwaysAllowDownloadSite(other.get(), facts));
  }
  auto safe = Make({});
  EXPECT_FALSE(PlanDownloadRow(ReadDownload(safe.get()).facts).always_allow);

  // Linked from a page without HTTPS, but sent with it: Chromium's own words.
  auto with_https = held({});
  ON_CALL(*with_https, GetUrlChain())
      .WillByDefault(ReturnRefOfCopy(std::vector<GURL>{GURL("https://files.test/report.dmg")}));
  const DownloadReading other_words = ReadDownload(with_https.get());
  EXPECT_NE(other_words.status, u"Not sent over HTTPS");
  EXPECT_FALSE(other_words.status.empty());
  EXPECT_FALSE(PlanDownloadRow(other_words.facts).always_allow);

  // Chromium's own check, before and after.
  auto* settings = HostContentSettingsMapFactory::GetForProfile(&profile_);
  const auto chromium_says = [&](DownloadItem* asked) {
    return GetInsecureDownloadStatusForDownload(&profile_, base::FilePath(FILE_PATH_LITERAL("/scratch/a.blend")),
                                                asked);
  };
  EXPECT_EQ(chromium_says(item.get()), DownloadItem::BLOCK);
  // A button made for another warning saves nothing.
  DownloadFacts stale = reading.facts;
  stale.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE;
  EXPECT_FALSE(AlwaysAllowDownloadSite(item.get(), stale));
  EXPECT_EQ(chromium_says(item.get()), DownloadItem::BLOCK);
  EXPECT_TRUE(AlwaysAllowDownloadSite(item.get(), reading.facts));
  EXPECT_EQ(chromium_says(item.get()), DownloadItem::SAFE);
  // That site only, and this file can still be kept.
  EXPECT_EQ(settings->GetContentSetting(GURL("http://other.test/"), GURL("http://other.test/"),
                                        ContentSettingsType::MIXEDSCRIPT),
            CONTENT_SETTING_BLOCK);
  EXPECT_TRUE(MayPressDownloadChoice(item.get(), reading.facts, DownloadCommands::KEEP));
  EXPECT_FALSE(PlanDownloadRow(ReadDownload(item.get()).facts).always_allow);
}

// A button answers only the warning it was made for.
TEST_F(DownloadChoicesTest, ButtonsAnswerOnlyTheirOwnWarning) {
  const Scenario both{.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE, .insecure = DownloadItem::BLOCK};
  auto item = Make(both);
  const DownloadFacts shown = ReadDownload(item.get()).facts;
  EXPECT_TRUE(SameWarning(shown, ReadDownload(item.get()).facts));
  // Kept for the connection: the file's own warning follows, also with a Keep,
  // which the old button must not press.
  ON_CALL(*item, GetInsecureDownloadStatus()).WillByDefault(Return(DownloadItem::VALIDATED));
  ON_CALL(*item, IsInsecure()).WillByDefault(Return(false));
  const DownloadFacts next = ReadDownload(item.get()).facts;
  EXPECT_TRUE(PlanOffers(PlanDownloadRow(next), DownloadCommands::KEEP));
  EXPECT_FALSE(SameWarning(shown, next));
  // A verdict that arrives meanwhile is another warning too.
  ON_CALL(*item, GetDangerType()).WillByDefault(Return(download::DOWNLOAD_DANGER_TYPE_UNCOMMON_CONTENT));
  EXPECT_FALSE(SameWarning(next, ReadDownload(item.get()).facts));
}

// A danger that changes while the words and buttons stay the same still makes
// the entry again: its buttons would otherwise answer the old warning, and do
// nothing (SameWarning).
TEST_F(DownloadChoicesTest, AChangedDangerMakesTheEntryAgain) {
  int alike = 0;
  for (const auto state : {DownloadItem::IN_PROGRESS, DownloadItem::INTERRUPTED}) {
    std::vector<std::pair<int, DownloadEntryState>> seen;
    for (int danger = 0; danger < download::DOWNLOAD_DANGER_TYPE_MAX; ++danger) {
      if (danger == kRetiredDangerType || !ChromiumCallsDangerous(static_cast<DownloadDangerType>(danger))) continue;
      auto item = Make({.danger = static_cast<DownloadDangerType>(danger),
                        .state = state,
                        .reason = state == DownloadItem::INTERRUPTED ? download::DOWNLOAD_INTERRUPT_REASON_FILE_BLOCKED
                                                                     : download::DOWNLOAD_INTERRUPT_REASON_NONE});
      const DownloadReading reading = ReadDownload(item.get());
      const DownloadEntryState now = EntryStateOf(item.get(), reading, PlanDownloadRow(reading.facts), reading.status,
                                                  /*safe_file=*/false, /*expanded=*/true);
      for (const auto& [other, before] : seen) {
        SCOPED_TRACE(testing::Message() << "danger " << other << " and " << danger << " state " << state);
        // Everything an entry draws the same, as far as it can be told.
        if (before.status == now.status && before.summary == now.summary && before.secondary == now.secondary &&
            before.link == now.link && before.scanning == now.scanning && before.plan == now.plan) {
          ++alike;
          EXPECT_FALSE(SameWarning(before.facts, now.facts));
          EXPECT_NE(before, now);
        }
      }
      seen.emplace_back(danger, now);
    }
  }
  // Some warnings do read the same.
  EXPECT_GT(alike, 0);
  printf("DOWNLOAD_CHOICES checked %d pairs of warnings that read the same\n", alike);
}

// A press carries out a command only while the download still waits as it did
// when its button was made, and still offers it.
TEST_F(DownloadChoicesTest, APressCarriesOutOnlyWhatIsStillOffered) {
  auto item = Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE, .safe_browsing = false});
  const DownloadReading reading = ReadDownload(item.get());
  const DownloadFacts shown = reading.facts;
  ASSERT_TRUE(reading.link_command);
  EXPECT_TRUE(MayPressDownloadChoice(item.get(), shown, DownloadCommands::KEEP));
  EXPECT_TRUE(MayPressDownloadChoice(item.get(), shown, DownloadCommands::DISCARD));
  EXPECT_TRUE(MayPressDownloadChoice(item.get(), shown, *reading.link_command));
  for (const auto other : {DownloadCommands::OPEN_WHEN_COMPLETE, DownloadCommands::SHOW_IN_FOLDER,
                           DownloadCommands::BYPASS_DEEP_SCANNING, DownloadCommands::DEEP_SCAN})
    EXPECT_FALSE(MayPressDownloadChoice(item.get(), shown, other)) << other;
  // Expired since the button was drawn.
  DownloadItemModel(item.get()).SetEphemeralWarningUiShownTime(base::Time::Now() - base::Minutes(6));
  for (const auto command : {DownloadCommands::KEEP, DownloadCommands::DISCARD, *reading.link_command})
    EXPECT_FALSE(MayPressDownloadChoice(item.get(), shown, command)) << command;
  // Another danger since: the new warning's Keep is not the old button's.
  DownloadItemModel(item.get()).SetEphemeralWarningUiShownTime(std::nullopt);
  ON_CALL(*item, GetDangerType()).WillByDefault(Return(download::DOWNLOAD_DANGER_TYPE_UNCOMMON_CONTENT));
  EXPECT_TRUE(PlanOffers(PlanDownloadRow(ReadDownload(item.get()).facts), DownloadCommands::KEEP));
  EXPECT_FALSE(MayPressDownloadChoice(item.get(), shown, DownloadCommands::KEEP));
}

// The builds under test carry no Safe Browsing key, so a file held for its type never points to a switch that cannot turn anything on.
TEST_F(DownloadChoicesTest, AHeldFileTypeNeverOffersSafeBrowsing) {
  ASSERT_FALSE(SafeBrowsingAvailable());
  for (const bool safe_browsing : {true, false}) {
    auto item = Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE, .safe_browsing = safe_browsing});
    const DownloadReading reading = ReadDownload(item.get());
    EXPECT_NE(reading.link_command, std::make_optional(DownloadCommands::OPEN_SAFE_BROWSING_SETTING));
    EXPECT_EQ(reading.summary.find(u"Safe Browsing"), std::u16string::npos) << reading.summary;
    EXPECT_FALSE(reading.summary.empty());
  }
}

// Answers everything Chromium asks while it chooses where a download goes, with nothing to object to.
class QuietTarget : public DownloadTargetDeterminerDelegate {
 public:
  void GetInsecureDownloadStatus(DownloadItem*, const base::FilePath&, GetInsecureDownloadStatusCallback done) override {
    Post(base::BindOnce(std::move(done), DownloadItem::InsecureDownloadStatus::SAFE));
  }
  void NotifyExtensions(DownloadItem*, const base::FilePath&, NotifyExtensionsCallback done) override {
    Post(base::BindOnce(std::move(done), base::FilePath(), download::DownloadPathReservationTracker::UNIQUIFY));
  }
  void ReserveVirtualPath(DownloadItem*, const base::FilePath& path, bool,
                          download::DownloadPathReservationTracker::FilenameConflictAction, const base::FilePath&,
                          ReservedPathCallback done) override {
    Post(base::BindOnce(std::move(done), download::PathValidationResult::SUCCESS, path));
  }
  void RequestConfirmation(DownloadItem*, const base::FilePath& path, DownloadConfirmationReason,
                           ConfirmationCallback done) override {
    ADD_FAILURE() << "asked where to save " << path;
    Post(base::BindOnce(std::move(done), DownloadConfirmationResult::CONFIRMED, ui::SelectedFileInfo(path)));
  }
  void DetermineLocalPath(DownloadItem*, const base::FilePath& path, download::LocalPathCallback done) override {
    Post(base::BindOnce(std::move(done), path, path.BaseName()));
  }
  void CheckDownloadUrl(DownloadItem*, const base::FilePath&, CheckDownloadUrlCallback done) override {
    Post(base::BindOnce(std::move(done), download::DOWNLOAD_DANGER_TYPE_NOT_DANGEROUS));
  }
  void GetFileMimeType(const base::FilePath&, GetFileMimeTypeCallback done) override {
    Post(base::BindOnce(std::move(done), std::string()));
  }

 private:
  static void Post(base::OnceClosure task) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(task));
  }
};

// Without Google's download checks a file is not held for a type that is often legitimate, but one the file type
// policies call dangerous still is. No type has that level on a Mac in the list Chromium ships; the list can be
// updated without a new browser, so the types here are made up.
TEST_F(DownloadChoicesTest, OnlyOftenLegitimateTypesAreSavedWithoutGooglesChecks) {
  using safe_browsing::DownloadFileType;
  ASSERT_FALSE(GoogleSafeBrowsingServicesAvailable());
  auto config = std::make_unique<safe_browsing::DownloadFileTypeConfig>();
  const auto level = [](DownloadFileType* type, DownloadFileType::DangerLevel danger) {
    type->set_uma_value(-1);
    auto* settings = type->add_platform_settings();
    settings->set_danger_level(danger);
    settings->set_auto_open_hint(DownloadFileType::DISALLOW_AUTO_OPEN);
  };
  level(config->mutable_default_file_type(), DownloadFileType::NOT_DANGEROUS);
  for (const auto& [extension, danger] : {std::pair{"kindabad", DownloadFileType::ALLOW_ON_USER_GESTURE},
                                          std::pair{"bad", DownloadFileType::DANGEROUS}}) {
    auto* type = config->add_file_types();
    type->set_extension(extension);
    level(type, danger);
  }
  safe_browsing::FileTypePoliciesTestOverlay policies;
  policies.SwapConfig(config);

  DownloadPrefs prefs(&profile_);
  prefs.SkipSanitizeDownloadTargetPathForTesting();
  prefs.SetDownloadPath(profile_.GetPath().AppendASCII("downloads"));
  QuietTarget target;
  const auto danger_of = [&](const std::string& name) {
    auto item = Make({});
    const GURL url("https://files.test/" + name);
    ON_CALL(*item, GetURL()).WillByDefault(ReturnRefOfCopy(url));
    ON_CALL(*item, GetOriginalUrl()).WillByDefault(ReturnRefOfCopy(url));
    ON_CALL(*item, GetUrlChain()).WillByDefault(ReturnRefOfCopy(std::vector<GURL>{url}));
    ON_CALL(*item, GetReferrerUrl()).WillByDefault(ReturnRefOfCopy(url));
    ON_CALL(*item, GetRequestInitiator()).WillByDefault(ReturnRefOfCopy(std::optional<url::Origin>()));
    ON_CALL(*item, GetForcedFilePath()).WillByDefault(ReturnRefOfCopy(base::FilePath()));
    ON_CALL(*item, GetTargetFilePath()).WillByDefault(ReturnRefOfCopy(base::FilePath()));
    ON_CALL(*item, GetFullPath()).WillByDefault(ReturnRefOfCopy(base::FilePath()));
    ON_CALL(*item, GetTargetDisposition()).WillByDefault(Return(DownloadItem::TARGET_DISPOSITION_OVERWRITE));
    ON_CALL(*item, GetTransitionType()).WillByDefault(Return(ui::PAGE_TRANSITION_LINK));
    ON_CALL(*item, HasUserGesture()).WillByDefault(Return(true));
    base::test::TestFuture<download::DownloadTargetInfo, DownloadFileType::DangerLevel> result;
    DownloadTargetDeterminer::Start(item.get(), base::FilePath(), download::DownloadPathReservationTracker::UNIQUIFY,
                                    &prefs, &target, result.GetCallback());
    return std::pair(result.Get<0>().danger_type, result.Get<1>());
  };
  EXPECT_EQ(danger_of("notes.txt"),
            std::pair(download::DOWNLOAD_DANGER_TYPE_NOT_DANGEROUS, DownloadFileType::NOT_DANGEROUS));
  EXPECT_EQ(danger_of("tool.kindabad"),
            std::pair(download::DOWNLOAD_DANGER_TYPE_NOT_DANGEROUS, DownloadFileType::NOT_DANGEROUS));
  EXPECT_EQ(danger_of("tool.bad"),
            std::pair(download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE, DownloadFileType::DANGEROUS));
}

// Crescent's Safe Browsing proxy is chosen only among its own addresses (or one
// on this computer, for tests). By default releases use production and every
// other build uses dev. Chromium's Google-only services stay off.
TEST(SafeBrowsingProxyTest, OnlyCrescentsProxiesOrOneOnThisComputer) {
  for (const char* good : {"https://safebrowsing.crescentbrowser.com/v4",
                           "https://safebrowsing-dev.crescentbrowser.com/v4",
                           "http://localhost:8123/v4", "http://127.0.0.1:9/v4",
                           "https://localhost/v4"}) {
    EXPECT_EQ(ParseSafeBrowsingProxy(good), good);
  }
  for (const char* bad : {"", "off", "https://safebrowsing.crescentbrowser.com",
                          "https://safebrowsing.crescentbrowser.com/v4/",
                          "https://safebrowsing.crescentbrowser.com:8443/v4",
                          "http://safebrowsing.crescentbrowser.com/v4",
                          "https://safebrowsing.googleapis.com/v4",
                          "https://evil.example/v4", "https://localhost.evil.example/v4",
                          "https://user:pw@safebrowsing.crescentbrowser.com/v4",
                          "https://safebrowsing.crescentbrowser.com/v4?key=1",
                          "ftp://localhost/v4", "http://192.168.1.2/v4"}) {
    EXPECT_EQ(ParseSafeBrowsingProxy(bad), "") << bad;
  }
  base::CommandLine none(base::CommandLine::NO_PROGRAM);
  EXPECT_STREQ(DefaultSafeBrowsingProxy(/*official_build=*/true),
               "https://safebrowsing.crescentbrowser.com/v4");
  EXPECT_STREQ(DefaultSafeBrowsingProxy(/*official_build=*/false),
               "https://safebrowsing-dev.crescentbrowser.com/v4");
  EXPECT_EQ(SafeBrowsingProxyFor(none),
            DefaultSafeBrowsingProxy(kOfficialBuild));
  base::CommandLine dev(base::CommandLine::NO_PROGRAM);
  dev.AppendSwitchASCII(kSafeBrowsingProxySwitch, kDevelopmentSafeBrowsingProxy);
  EXPECT_EQ(SafeBrowsingProxyFor(dev), kDevelopmentSafeBrowsingProxy);
  base::CommandLine off(base::CommandLine::NO_PROGRAM);
  off.AppendSwitchASCII(kSafeBrowsingProxySwitch, "off");
  EXPECT_EQ(SafeBrowsingProxyFor(off), "");
  // This test binary runs with neither a proxy (main turns it off) nor a key.
  EXPECT_FALSE(SafeBrowsingProxyConfigured());
  EXPECT_FALSE(GoogleSafeBrowsingServicesAvailable());
}

// Chromium's popup's protection on the list's choices: a press too soon after
// they appear or move, in a burst, a held key's repeats, or while a floating
// window lies over them, does nothing.
TEST_F(DownloadChoicesTest, ChoicesWaitAfterTheyAppearMoveOrAreUncovered) {
  const base::TimeDelta wait = views::GetDoubleClickInterval();
  const auto click = [](base::TimeTicks at) {
    return ui::MouseEvent(ui::EventType::kMousePressed, gfx::Point(), gfx::Point(), at, ui::EF_LEFT_MOUSE_BUTTON,
                          ui::EF_LEFT_MOUSE_BUTTON);
  };
  const auto key = [](base::TimeTicks at, int flags) {
    return ui::KeyEvent(ui::EventType::kKeyPressed, ui::VKEY_SPACE, flags, at);
  };
  const auto soon = [] { return base::TimeTicks::Now(); };
  const auto later = [wait] { return base::TimeTicks::Now() + 3 * wait; };
  {  // Just shown: nothing, by pointer or key; after the wait, both.
    DownloadChoiceGuard pointer, keyboard, patient, typing;
    for (DownloadChoiceGuard* guard : {&pointer, &keyboard, &patient, &typing}) guard->Restart();
    EXPECT_TRUE(pointer.Ignores(click(soon())));
    EXPECT_TRUE(keyboard.Ignores(key(soon(), ui::EF_NONE)));
    EXPECT_FALSE(patient.Ignores(click(later())));
    EXPECT_FALSE(typing.Ignores(key(later(), ui::EF_NONE)));
  }
  {  // A burst of clicks, and a held key.
    DownloadChoiceGuard guard, held;
    guard.Restart();
    held.Restart();
    const base::TimeTicks at = later();
    EXPECT_FALSE(guard.Ignores(click(at)));
    EXPECT_TRUE(guard.Ignores(click(at + wait / 2)));
    EXPECT_TRUE(held.Ignores(key(later(), ui::EF_IS_REPEAT)));
  }
  {  // Moved under the pointer, as rows that come and go move them: the wait
     // starts again.
    DownloadChoiceGuard moved;
    EXPECT_FALSE(moved.Ignores(click(soon())));  // Never shown: no wait.
    moved.Restart();
    EXPECT_TRUE(moved.Ignores(click(soon())));
  }
  {  // Covered: nothing at all; uncovered: the wait again, by itself (no other
     // wait started here).
    DownloadChoiceGuard covered;
    covered.SetCovered(true);
    EXPECT_TRUE(covered.Ignores(click(later())));
    covered.SetCovered(false);
    EXPECT_TRUE(covered.Ignores(click(soon())));
    DownloadChoiceGuard uncovered;
    uncovered.SetCovered(true);
    uncovered.SetCovered(false);
    EXPECT_FALSE(uncovered.Ignores(click(later())));
    // Told again that nothing covers it, the wait does not start over.
    DownloadChoiceGuard steady;
    steady.SetCovered(false);
    EXPECT_FALSE(steady.Ignores(click(soon())));
  }
}

// Rows show and speak a name even for a download blocked before it had a
// place, with nothing in it that would reorder the text.
TEST_F(DownloadChoicesTest, RowsAreNamedWithoutAPlace) {
  auto blocked = Make({.state = DownloadItem::INTERRUPTED,
                       .reason = download::DOWNLOAD_INTERRUPT_REASON_FILE_BLOCKED});
  ON_CALL(*blocked, GetFileNameToReportUser()).WillByDefault(Return(base::FilePath()));
  EXPECT_EQ(DownloadRowName(blocked.get()), u"report.dmg");
  EXPECT_NE(ReadDownload(blocked.get()).warning_row_name.find(u"report.dmg"), std::u16string::npos);
  // One still being prepared has no name to show yet.
  auto preparing = Make({});
  ON_CALL(*preparing, GetFileNameToReportUser()).WillByDefault(Return(base::FilePath()));
  EXPECT_TRUE(DownloadRowName(preparing.get()).empty());
  // A right-to-left override in a name is not shown or spoken.
  auto reordering = Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE});
  ON_CALL(*reordering, GetFileNameToReportUser())
      .WillByDefault(Return(base::FilePath::FromUTF8Unsafe("invoice\xe2\x80\xae" "fdp.dmg")));
  EXPECT_EQ(DownloadRowName(reordering.get()), u"invoicefdp.dmg");
  EXPECT_EQ(ReadDownload(reordering.get()).warning_row_name.find(u'\u202e'), std::u16string::npos);
}

// A private window's downloads are in its own download manager.
TEST_F(DownloadChoicesTest, PrivateWindowsActOnTheirOwnDownloads) {
  auto item = Make({});
  Profile* off_the_record = profile_.GetPrimaryOTRProfile(/*create_if_needed=*/true);
  auto manager = std::make_unique<NiceMock<content::MockDownloadManager>>();
  ON_CALL(*manager, GetDownloadByGuid(std::string("guid"))).WillByDefault(Return(item.get()));
  off_the_record->SetDownloadManagerForTesting(std::move(manager));
  EXPECT_EQ(FindListedDownload(off_the_record, "guid"), item.get());
  EXPECT_EQ(FindListedDownload(off_the_record, "another"), nullptr);
}

// Where the window's list can't show what Chromium's popup would list, the
// popup opens; the list stands in only where it can be seen.
TEST_F(DownloadChoicesTest, ThePopupStaysShutOnlyWhereTheListShows) {
  const PopupDownload waiting{.listable = true, .must_be_seen = true, .waits = true};
  const PopupDownload blocked{.listable = true, .must_be_seen = true};
  const PopupDownload done{.listable = true};
  const PopupDownload another{.must_be_seen = true, .waits = true};  // Another Profile's, or an offline item.
  const DownloadListSurfaces button{.on_screen = true, .button = true};
  const DownloadListSurfaces list{.on_screen = true, .list_open = true};
  const DownloadListSurfaces library{.on_screen = true, .library = true};
  const DownloadListSurfaces corner{.on_screen = true, .corner = true};
  // The Library on Media, Spaces or Archive, and tabs on top with the tab strip
  // out of sight in full screen: nothing on screen shows it.
  const DownloadListSurfaces none{.on_screen = true};
  const struct {
    const char* name;
    PopupDownload download;
    DownloadListSurfaces at;
    bool stays_shut;
  } cases[] = {
      {"button", waiting, button, true},
      {"button, blocked", blocked, button, true},
      {"open list", waiting, list, true},
      {"Library's Downloads page", waiting, library, true},
      {"Library's Downloads page, blocked", blocked, library, true},
      {"hidden sidebar, waiting", waiting, corner, true},
      {"hidden sidebar, blocked: no corner", blocked, corner, false},
      {"nothing showing it", waiting, none, false},
      {"nothing showing it, blocked", blocked, none, false},
      {"minimized or hidden window", waiting, {.button = true}, false},
      {"another Profile's warning", another, button, false},
      {"another Profile's warning, corner", another, corner, false},
      {"nothing to be seen", done, none, true},
      {"another Profile's finished download", {}, button, true},
  };
  for (const auto& expected : cases) {
    SCOPED_TRACE(expected.name);
    EXPECT_EQ(ListStandsInForPopup(expected.download, expected.at), expected.stays_shut);
    ++compared_;
  }
  EXPECT_EQ(compared_, 14);
}

// A private window's popup lists the regular Profile's downloads too, which the
// private window's own list doesn't: their warnings are Chromium's to show there.
TEST_F(DownloadChoicesTest, APrivateWindowsPopupListsDownloadsItsListCannot) {
  Item* item = Keep(Make({.danger = download::DOWNLOAD_DANGER_TYPE_DANGEROUS_FILE}));
  Profile* off_the_record = profile_.GetPrimaryOTRProfile(/*create_if_needed=*/true);
  content::MockDownloadManager* regular_manager = ManagerOf(&profile_, {item});
  content::MockDownloadManager* private_manager = ManagerOf(off_the_record, {});
  auto regular = PopupServiceOf(&profile_, regular_manager);
  auto incognito = PopupServiceOf(off_the_record, private_manager);
  incognito->InitializeOriginalNotifier(regular_manager);
  task_environment_.RunUntilIdle();
  const DownloadListSurfaces button{.on_screen = true, .button = true};
  for (const bool partial : {true, false}) {
    SCOPED_TRACE(partial);
    auto own = PopupListing(regular.get(), nullptr, partial);
    ASSERT_EQ(own.size(), 1u);
    EXPECT_TRUE(ListStandsInForPopup(ReadPopupDownload(&profile_, own[0].get()), button));
    auto others = PopupListing(incognito.get(), nullptr, partial);
    ASSERT_EQ(others.size(), 1u);
    const PopupDownload read = ReadPopupDownload(off_the_record, others[0].get());
    EXPECT_FALSE(read.listable);
    EXPECT_TRUE(read.must_be_seen);
    EXPECT_FALSE(ListStandsInForPopup(read, button));
  }
  // Reading the list marks nothing seen.
  EXPECT_FALSE(DownloadItemModel(item).GetEphemeralWarningUiShownTime());
  incognito->Shutdown();
  regular->Shutdown();
}

// A floating window holds back the whole of the hover list, as it holds back
// Chromium's popup; in the Library, part of the browser window, only the choices
// of an entry it lies over.
TEST_F(DownloadChoicesTest, AFloatingWindowHoldsBackOnlyWhatItCovers) {
  for (const bool entry_covered : {false, true}) {
    SCOPED_TRACE(entry_covered);
    EXPECT_EQ(ProtectFromFloatingWindow(true, false, entry_covered), DownloadProtection{});
    EXPECT_EQ(ProtectFromFloatingWindow(false, false, entry_covered), DownloadProtection{});
    EXPECT_EQ(ProtectFromFloatingWindow(true, true, entry_covered),
              (DownloadProtection{.row = true, .choices = true}));
    EXPECT_EQ(ProtectFromFloatingWindow(false, true, entry_covered),
              (DownloadProtection{.row = false, .choices = entry_covered}));
  }
}

// Chromium's popup opens a warning page only for a download in the list it
// holds, and ends the browser for any other: a web app's download is in its app
// window's list alone, and only the newest thirty are in any.
TEST_F(DownloadChoicesTest, OnlyAListedDownloadHasAWarningPage) {
  const Scenario prompt{.danger = download::DOWNLOAD_DANGER_TYPE_PROMPT_FOR_LOCAL_PASSWORD_SCANNING,
                        .age = base::Hours(1),
                        .id = 100};
  Item* old = Keep(Make(prompt), /*new_one=*/false);
  Scenario from_app = prompt;
  from_app.age = base::Seconds(5);
  from_app.id = 101;
  Item* apps = Keep(Make(from_app), /*new_one=*/false);
  const webapps::AppId app = "abcdefghijklmnopabcdefghijklmnop";
  DownloadItemWebAppData::CreateAndAttachToItem(apps, app);
  std::vector<download::DownloadItem*> items = {old, apps};
  for (int i = 0; i < 30; ++i)
    items.push_back(Keep(Make({.state = DownloadItem::COMPLETE, .age = base::Minutes(i + 1), .id = 200 + i}),
                         /*new_one=*/false));
  auto service = PopupServiceOf(&profile_, ManagerOf(&profile_, items));
  EXPECT_TRUE(PlanDownloadRow(ReadDownload(old).facts).chromium_dialog);
  EXPECT_FALSE(PopupFullListHolds(service.get(), nullptr, old));
  EXPECT_FALSE(PopupFullListHolds(service.get(), nullptr, apps));
  EXPECT_TRUE(PopupFullListHolds(service.get(), &app, apps));
  EXPECT_FALSE(PopupFullListHolds(service.get(), &app, old));
  EXPECT_TRUE(PopupFullListHolds(service.get(), nullptr, items[2]));
  // What the popup would have: no row for either, so no page it could open.
  DownloadBubbleContentsViewInfo contents(PopupListing(service.get(), nullptr, /*partial=*/false));
  EXPECT_EQ(contents.row_list_view_info().rows().size(), 30u);
  for (Item* item : {old, apps})
    EXPECT_FALSE(contents.GetDownloadModel(OfflineItemUtils::GetContentIdForDownload(item)));
  service->Shutdown();
}

// A download count never makes a download manager: a private window's is made
// when something first needs it, and counted from then on.
TEST_F(DownloadChoicesTest, CountingWaitsForADownloadManager) {
  Profile* off_the_record = profile_.GetPrimaryOTRProfile(/*create_if_needed=*/true);
  ASSERT_FALSE(DownloadCoreServiceFactory::GetForBrowserContext(off_the_record)->HasCreatedDownloadManager());
  auto manager = std::make_unique<NiceMock<content::MockDownloadManager>>();
  content::MockDownloadManager* made = manager.get();
  off_the_record->SetDownloadManagerForTesting(std::move(manager));
  EXPECT_CALL(*made, AddObserver(testing::_)).Times(0);
  DownloadCount count(off_the_record, base::DoNothing());
  task_environment_.RunUntilIdle();
  EXPECT_FALSE(count.attached());
  testing::Mock::VerifyAndClearExpectations(made);
  // Another Profile's manager is none of this count's business.
  DownloadManagerMade(&profile_);
  task_environment_.RunUntilIdle();
  EXPECT_FALSE(count.attached());
  // Chromium says it has made this Profile's: the count starts, once.
  EXPECT_CALL(*made, AddObserver(testing::_)).Times(1);
  DownloadManagerMade(off_the_record);
  DownloadManagerMade(off_the_record);
  task_environment_.RunUntilIdle();
  EXPECT_TRUE(count.attached());
}

// The ring follows a download as it runs, pauses and finishes; a finished one
// is news in every window until somebody looks at a list, and only when it was
// seen running: not one from the history, nor one that was cancelled.
TEST_F(DownloadChoicesTest, TheRingFollowsTheDownloads) {
  using State = DownloadRing::State;
  Item* running = Keep(Make({.age = base::Minutes(2), .id = 1}));
  Item* newer = Keep(Make({.age = base::Minutes(1), .id = 2}));
  Item* history = Keep(Make({.state = DownloadItem::COMPLETE, .age = base::Days(3), .id = 3}));
  ON_CALL(*newer, GetReceivedBytes()).WillByDefault(Return(10));
  auto manager = std::make_unique<NiceMock<content::MockDownloadManager>>();
  Hold(*manager, &profile_, {running, newer, history});
  profile_.SetDownloadManagerForTesting(std::move(manager));
  int changes = 0;
  DownloadCount count(&profile_, base::BindLambdaForTesting([&] { ++changes; }));
  DownloadCount another_window(&profile_, base::DoNothing());
  EXPECT_FALSE(count.ring().shown());
  DownloadManagerMade(&profile_);
  task_environment_.RunUntilIdle();
  EXPECT_EQ(count.count(), 2);
  EXPECT_EQ(count.ring(), (DownloadRing{State::kRunning, 0.1}));  // The newest: first in the list.
  EXPECT_GT(changes, 0);
  // Its progress alone is a change.
  changes = 0;
  ON_CALL(*newer, GetReceivedBytes()).WillByDefault(Return(60));
  newer->NotifyObserversDownloadUpdated();
  EXPECT_EQ(count.ring(), (DownloadRing{State::kRunning, 0.6}));
  EXPECT_EQ(changes, 1);
  newer->NotifyObserversDownloadUpdated();
  EXPECT_EQ(changes, 1);
  // Paused, it gives way to the one that runs.
  ON_CALL(*newer, IsPaused()).WillByDefault(Return(true));
  newer->NotifyObserversDownloadUpdated();
  EXPECT_EQ(count.ring(), (DownloadRing{State::kRunning, 0.5}));
  // Cancelled: no news. The paused one is left.
  ON_CALL(*running, GetState()).WillByDefault(Return(DownloadItem::CANCELLED));
  running->NotifyObserversDownloadUpdated();
  EXPECT_EQ(count.ring(), (DownloadRing{State::kPaused, 0.6}));
  // Finished: a full ring, in the other window as well.
  ON_CALL(*newer, GetState()).WillByDefault(Return(DownloadItem::COMPLETE));
  newer->NotifyObserversDownloadUpdated();
  EXPECT_EQ(count.count(), 0);
  EXPECT_EQ(count.ring().state, State::kFinished);
  EXPECT_EQ(another_window.ring().state, State::kFinished);
  // One from the history that is only touched is none.
  history->NotifyObserversDownloadUpdated();
  {
    DownloadCount later(&profile_, base::DoNothing());  // A window opened meanwhile.
    EXPECT_EQ(later.ring().state, State::kFinished);
  }
  MarkDownloadsSeen(&profile_);
  EXPECT_FALSE(count.ring().shown());
  EXPECT_FALSE(another_window.ring().shown());
  history->NotifyObserversDownloadUpdated();
  EXPECT_FALSE(count.ring().shown());
}

}  // namespace
}  // namespace crescent

// As Chromium's own unit tests start (chrome/test/base/run_all_unittests.cc):
// Chrome's content clients, a Profile-ready suite and no network.
namespace {

class TestContentBrowserClient : public ChromeContentBrowserClient {
 public:
  void OnNetworkServiceCreated(network::mojom::NetworkService*) override {}
};

std::unique_ptr<content::UnitTestTestSuite::ContentClients> CreateContentClients() {
  auto clients = std::make_unique<content::UnitTestTestSuite::ContentClients>();
  clients->content_client = std::make_unique<ChromeContentClient>();
  clients->content_browser_client = std::make_unique<TestContentBrowserClient>();
  clients->content_utility_client = std::make_unique<ChromeContentUtilityClient>();
  return clients;
}

}  // namespace

int main(int argc, char** argv) {
  base::PlatformThread::SetName("MainThread");
#if BUILDFLAG(IS_WIN)
  // A test browser process asks how Chrome is installed (as chrome/test/base/run_all_unittests.cc answers it).
  install_static::ScopedInstallDetails install_details;
#endif
  content::UnitTestTestSuite suite(new ChromeUnitTestSuite(argc, argv), base::BindRepeating(CreateContentClients));
  // The choices are tested as a build without Safe Browsing shows them.
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kSafeBrowsingProxySwitch, "off");
  base::TestIOThread io_thread(base::TestIOThread::kAutoStart);
  mojo::core::ScopedIPCSupport ipc(io_thread.task_runner(), mojo::core::ScopedIPCSupport::ShutdownPolicy::FAST);
  return base::LaunchUnitTestsSerially(argc, argv,
                                       base::BindOnce(&content::UnitTestTestSuite::Run, base::Unretained(&suite)));
}
