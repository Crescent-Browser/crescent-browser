// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_rules.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/supports_user_data.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_crx_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/chrome_paths_internal.h"
#include "components/download/public/common/download_item.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/download_item_utils.h"
#include "content/public/browser/download_manager.h"
#include "crescent/config_service.h"
#include "crescent/download_cleanup.h"
#include "crescent/download_rules_files.h"
#include "crescent/download_rules_hook.h"
#include "crescent/library_profile_observer.h"
#include "crescent/link_file_routes.h"
#include "crescent/notices.h"
#include "crescent/script_runner.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"
#include <native/core/config/places.h>
#if BUILDFLAG(IS_MAC)
#include "base/callback_list.h"
#include "base/files/file_util.h"
#include "base/memory/scoped_refptr.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/safe_browsing/safe_browsing_service.h"
#include "components/safe_browsing/content/common/file_type_policies/file_type_policies.h"
#include "components/safe_browsing/core/browser/db/database_manager.h"
#include "components/safe_browsing/core/common/safe_browsing_prefs.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/devtools_agent_host_observer.h"
#include "content/public/browser/web_contents.h"
#include "crescent/command_actions.h"
#include "crescent/download_open_mac.h"
#include "crescent/download_rules_mac.h"
#include "crescent/script_marks.h"
#include "url/origin.h"
#include "url/url_constants.h"
#include <native/core/config/program_rules.h>
#endif

namespace crescent {
namespace {

constexpr char kRuleDataKey[] = "crescent.download_rule";

// For a rule that opens the file: what is known when the rule is read, and holds until the file is opened.
struct DownloadStart {
  bool by_program = true;      // an extension, a script or a debugger started it, or may have
  bool programs_quiet = false;  // and none was on a page shortly before
  config::PlaceInputs places;  // so an app the rule names is the one local/paths.toml had then
};

struct RuleData : base::SupportsUserData::Data {
  RuleData();
  ~RuleData() override;
  config::DownloadPlan plan;
  base::FilePath directory;          // where the download was to go with the rule
  base::FilePath default_directory;  // what Chromium chose, for a rule that has to be left out after all
  base::FilePath default_name;
  DownloadStart start;
};

RuleData::RuleData() = default;
RuleData::~RuleData() = default;

RuleData* DataOf(download::DownloadItem* item) {
  return static_cast<RuleData*>(item->GetUserData(kRuleDataKey));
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

void Say(Profile* profile, const std::string& text) {
  if (!profile || text.empty()) return;
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (browser->GetProfile() != profile || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return true;
    found = browser;
    return false;
  });
  if (found) ShowTextNotice(found, base::UTF8ToUTF16(text));
}

config::DownloadsResolved CurrentRules() {
  ConfigService* service = ConfigService::Get();
  const config::DownloadsResolved* resolved = service ? service->downloads_resolved() : nullptr;
  return resolved ? *resolved : config::DownloadsResolved();
}

// The places that cost no call to the system; Documents, Desktop and Downloads are filled on a sequence that may block.
config::PlaceInputs PlacesNow() {
  config::PlaceInputs places;
  places.os = ThisOs();
  places.home = CommandHomeFolder();
  if (ConfigService* service = ConfigService::Get()) {
    places.config_folder = service->config_folder().AsUTF8Unsafe();
    if (const config::Value* merged = service->merged(config::kPathsFileName)) places.paths = config::ResolvePaths(*merged, ThisOs()).paths;
  }
  return places;
}

void FillSystemPlaces(config::PlaceInputs* places) {
  const auto folder_text = [](int key) {
    base::FilePath folder;
    return base::PathService::Get(key, &folder) ? folder.AsUTF8Unsafe() : std::string();
  };
  base::FilePath documents;
  if (chrome::GetUserDocumentsDirectory(&documents)) places->documents = documents.AsUTF8Unsafe();
  places->desktop = folder_text(base::DIR_USER_DESKTOP);
  places->downloads = folder_text(chrome::DIR_DEFAULT_DOWNLOADS);
}

DownloadTarget DecideOnDisk(DownloadTargetRequest request) {
  FillSystemPlaces(&request.places);
  return DecideDownloadTarget(std::move(request));
}

config::DownloadSubject SubjectOf(download::DownloadItem* item, Profile* profile, const base::FilePath& file_name) {
  config::DownloadSubject subject;
  subject.off_the_record = !profile->IsRegularProfile();
  const GURL& page = item->GetTabUrl().SchemeIsHTTPOrHTTPS() ? item->GetTabUrl() : item->GetReferrerUrl();
  if (page.SchemeIsHTTPOrHTTPS()) {
    subject.page_host = page.host();
    subject.site = net::registry_controlled_domains::GetDomainAndRegistry(page, net::registry_controlled_domains::EXCLUDE_PRIVATE_REGISTRIES);
  }
  if (item->GetURL().SchemeIsHTTPOrHTTPS()) subject.file_host = item->GetURL().host();
  subject.file_stem = file_name.RemoveExtension().AsUTF8Unsafe();
  subject.file_extension = base::FilePath(file_name.Extension()).AsUTF8Unsafe();
  subject.profile = LinkRouteProfileName(LocalProfileDisplayName(profile));
  base::Time::Exploded now;
  base::Time::Now().LocalExplode(&now);
  subject.date = base::StringPrintf("%04d-%02d-%02d", now.year, now.month, now.day_of_month);
  subject.time = base::StringPrintf("%02d%02d%02d", now.hour, now.minute, now.second);
  return subject;
}

#if BUILDFLAG(IS_MAC)
// The test switches, which an official build (every release) does not have: how many seconds a day of clean-up lasts, and a folder that stands in for the Trash.
#if !defined(OFFICIAL_BUILD)
constexpr char kTestDaySwitch[] = "crescent-test-download-day";

int TestDaySeconds() {
  int seconds = 0;
  const std::string text = base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(kTestDaySwitch);
  return base::StringToInt(text, &seconds) && seconds > 0 ? seconds : 0;
}
#else
int TestDaySeconds() {
  return 0;
}
#endif

// The wall clock in milliseconds since 1970, as clean-up counts it.
int64_t CleanupNowMs() {
  const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  const int day = TestDaySeconds();
  return day ? now / day * 86400 : now;
}

TrashResult TrashOne(const config::CleanupRecord& record) {
  base::FilePath test_folder;
#if !defined(OFFICIAL_BUILD)
  test_folder = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("crescent-test-download-trash");
#endif
  return MoveDownloadToTrash(record, test_folder);
}

// Reads the whole file to see that it is the one that was downloaded, then keeps the record. Returns what to tell the person.
std::string RecordOnDisk(config::DownloadPlan plan, FinishedDownload download, base::FilePath store, std::string guid, int64_t completed_ms) {
  DownloadRecordLook look = LookAtFinishedDownload(plan, download);
  if (look.record) {
    look.record->completed_ms = completed_ms;
    RecordDownloadForCleanup(store, std::move(*look.record), guid);
  }
  return look.notice;
}

// ---- Opening a finished file ----

int64_t OpenClockMs() {
  return base::TimeTicks::Now().since_origin().InMilliseconds();
}

// Whether what a debugger is attached to, or was until now, belongs to a normal window, or may: a script that drives the browser can click in a page as a person does.
// A private window is not looked at, or a download's fate would tell of it. The browser itself is no page: who holds only that has clicked nothing yet.
bool MayBeInNormalWindow(content::DevToolsAgentHost* host) {
  const std::string type = host->GetType();
  if (type == content::DevToolsAgentHost::kTypeBrowser) return false;
  content::WebContents* page = host->GetWebContents();
  // The host of a tab that is gone cannot be asked for its context.
  content::BrowserContext* context = page ? page->GetBrowserContext() : type == content::DevToolsAgentHost::kTypeTab ? nullptr : host->GetBrowserContext();
  return !context || Profile::FromBrowserContext(context)->IsRegularProfile();
}

bool IsAnyPageDebugged() {
  return std::ranges::any_of(content::DevToolsAgentHost::GetAll(), [](const auto& host) { return host->IsAttached() && MayBeInNormalWindow(host.get()); });
}

// The time without a debugger or a script that a download needs before it. An official build has no way to change it.
int64_t QuietMs() {
#if !defined(OFFICIAL_BUILD)
  // For the live test, whose clicks are a debugger's.
  int seconds = 0;
  if (base::StringToInt(base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII("crescent-test-download-quiet"), &seconds) && seconds > 0) return seconds * int64_t{1000};
#endif
  return config::kDownloadProgramQuietMs;
}

// Watches for debuggers and script sessions that let go, while a rule has `open_with`. One that is still there is asked for by MayBeByProgram.
class ProgramWatch : public content::DevToolsAgentHostObserver {
 public:
  // Made with the browser's first window (EnsureHooksBrowser), before a page of it can have been touched. It runs from then until the rules are read, so that nothing is
  // missed and a download right after the start is not refused for what nobody knows.
  ProgramWatch() { Begin(/*nothing_before=*/true); }
  ProgramWatch(const ProgramWatch&) = delete;
  ProgramWatch& operator=(const ProgramWatch&) = delete;
  ~ProgramWatch() override { Set(false); }

  void Set(bool on) {
    if (on == watch_.running()) return;
    if (on) {
      Begin(/*nothing_before=*/false);
    } else {
      scripts_ = base::CallbackListSubscription();
      content::DevToolsAgentHost::RemoveObserver(this);
      watch_.Stop();
    }
  }
  bool Quiet() const { return watch_.Quiet(OpenClockMs(), QuietMs()); }

  // content::DevToolsAgentHostObserver:
  void DevToolsAgentHostDetached(content::DevToolsAgentHost* host) override {
    if (MayBeInNormalWindow(host)) Seen();
  }

 private:
  void Begin(bool nothing_before) {
    watch_.Start(OpenClockMs(), nothing_before);
    content::DevToolsAgentHost::AddObserver(this);
    scripts_ = AddScriptMarksChanged(base::BindRepeating(&ProgramWatch::Seen, base::Unretained(this)));
  }
  void Seen() { watch_.Seen(OpenClockMs()); }

  config::DownloadProgramWatch watch_;
  base::CallbackListSubscription scripts_;
};

// Asked when the download starts. Only what a page starts, by a link or by itself, can be the person's own click; whether it was one is HasUserGesture.
bool MayBeByProgram(download::DownloadItem* item) {
  const download::DownloadSource source = item->GetDownloadSource();
  if (source != download::DownloadSource::NAVIGATION && source != download::DownloadSource::FROM_RENDERER) return true;
  constexpr char kExtensionScheme[] = "chrome-extension";
  const auto& initiator = item->GetRequestInitiator();
  if ((initiator && initiator->scheme() == kExtensionScheme) || item->GetTabUrl().SchemeIs(kExtensionScheme)) return true;
  return ScriptSessionCount() > 0 || IsAnyPageDebugged();
}

// Which download, all the way to its app.
struct OpenTicket {
  std::string rule_id;
  std::string rule_file;
  std::string guid;
  base::FilePath file;
  int64_t number = 0;  // DownloadOpenStatus
  uint64_t list = 0;   // the malware list of Safe Browsing its addresses were looked up in and are not on; 0: none
};

// One finished download on its way to being opened.
struct OpenRequest {
  OpenRequest();
  OpenRequest(OpenRequest&&);
  OpenRequest& operator=(OpenRequest&&);
  ~OpenRequest();
  OpenTicket ticket;
  config::DownloadPlan plan;
  FinishedDownload finished;
  config::DownloadOpenFacts facts;
  config::PlaceInputs places;
  std::vector<GURL> urls;  // every address on the way
};
OpenRequest::OpenRequest() = default;
OpenRequest::OpenRequest(OpenRequest&&) = default;
OpenRequest& OpenRequest::operator=(OpenRequest&&) = default;
OpenRequest::~OpenRequest() = default;

struct OpenAnswer {
  OpenAnswer();
  OpenAnswer(OpenAnswer&&);
  OpenAnswer& operator=(OpenAnswer&&);
  ~OpenAnswer();
  OpenTicket ticket;
  std::string refusal;  // empty: open `held` with `app`
  bool named_app = false;
  base::FilePath app;
  std::unique_ptr<HeldDownload> held;
};
OpenAnswer::OpenAnswer() = default;
OpenAnswer::OpenAnswer(OpenAnswer&&) = default;
OpenAnswer& OpenAnswer::operator=(OpenAnswer&&) = default;
OpenAnswer::~OpenAnswer() = default;

config::DownloadDanger DangerOf(download::DownloadItem* item) {
  switch (item->GetDangerType()) {
    case download::DOWNLOAD_DANGER_TYPE_NOT_DANGEROUS:
      return config::DownloadDanger::kNotDangerous;
    // Not an answer about the file yet, or one that says nobody looked.
    case download::DOWNLOAD_DANGER_TYPE_MAYBE_DANGEROUS_CONTENT:
    case download::DOWNLOAD_DANGER_TYPE_ASYNC_SCANNING:
      return config::DownloadDanger::kUnknown;
    default:
      return config::DownloadDanger::kWarned;  // also what the person kept despite a warning, and what a policy lets through
  }
}

// Why `app`, which local/paths.toml names, is not used, or empty: it has to be an app that is there and that nobody else can change, named by files that nobody else
// can change, as an app that an entry of commands.jsonc opens (LookAtCommandPath). `rule_file` is the one that holds the rule. `real` is the app with every link followed.
std::string NamedAppRefusal(const base::FilePath& app, const base::FilePath& config_folder, const std::string& rule_file, base::FilePath* real) {
  for (const std::string& declaring : {rule_file, std::string(config::kPathsFileName)}) {
    const CommandPathFacts facts = LookAtCommandPath(app, config_folder, declaring);
    const std::string shown = config::ShortenedPath(app.AsUTF8Unsafe());
    if (!facts.exists) return shown + " is not there";
    if (!facts.folder || !facts.program || !facts.real.MatchesFinalExtension(".app")) return shown + " is not an app";
    if (!facts.skipped.empty()) {
      const std::string why = config::WithShortFolder(facts.skipped);
      return shown + " is not used: " + (facts.pointed ? config::PointedAtReason(why, config::ShortenedPath(facts.real.AsUTF8Unsafe())) : why);
    }
    *real = facts.real;
  }
  // The bundle is a folder. What macOS runs is a file in it.
  const std::string program = AppProgramRefusal(*real, ProgramOfApp(*real));
  return program.empty() ? std::string() : config::ShortenedPath(real->AsUTF8Unsafe()) + " is not used: " + config::WithShortFolder(program);
}

OpenAnswer LookToOpen(OpenRequest request) {
  OpenAnswer answer;
  answer.ticket = std::move(request.ticket);
  DownloadToOpen look = LookAtDownloadToOpen(request.plan, request.finished, request.facts);
  const config::DownloadOpenDecision decision = config::DecideDownloadOpen(request.plan.open_with, look.facts, request.places);
  if (!decision.open) {
    // The look stops at a reason of its own, and the facts it did not reach then refuse in words that say less.
    answer.refusal = look.refusal.empty() ? decision.refusal : look.refusal;
    return answer;
  }
  answer.named_app = !decision.program.empty();
  if (answer.named_app) {
    answer.refusal = NamedAppRefusal(base::FilePath::FromUTF8Unsafe(decision.program), base::FilePath::FromUTF8Unsafe(request.places.config_folder), request.plan.rule_file, &answer.app);
    if (!answer.refusal.empty()) return answer;
  } else {
    answer.app = DefaultAppForDownload(look.path.BaseName());
    if (answer.app.empty()) {
      answer.refusal = "this Mac has no app for this type of file";
      return answer;
    }
  }
  answer.held = HeldDownload::Hold(look.path, std::move(look.file));
  if (!answer.held) answer.refusal = "it is not known to be the file that was downloaded";
  return answer;
}

#if !defined(OFFICIAL_BUILD)
// The live test's stand-in for the opener, which an official build does not have: a line of `file` for each file that would be opened, and nothing is started.
constexpr char kTestOpenerSwitch[] = "crescent-test-download-opener";

bool RecordOpening(const base::FilePath& file, const base::FilePath& app, std::unique_ptr<HeldDownload> held) {
  return base::AppendToFile(file, app.AsUTF8Unsafe() + "\t" + held->WhereNow().AsUTF8Unsafe() + "\n");
}
#endif

// The lists that count for this Profile; null when Safe Browsing is off for it.
scoped_refptr<safe_browsing::SafeBrowsingDatabaseManager> ListsOf(Profile* profile) {
  auto* service = g_browser_process->safe_browsing_service();
  if (!service || !safe_browsing::IsSafeBrowsingEnabled(*profile->GetPrefs())) return nullptr;
  return service->database_manager();
}

// Nothing is opened, and nobody is told, once this has begun.
bool IsEnding(Profile* profile) {
  return !profile || profile->ShutdownStarted() || browser_shutdown::HasShutdownStarted() || browser_shutdown::IsTryingToQuit();
}

void OpenNow(OpenAnswer answer, base::OnceCallback<void(bool)> done) {
  const base::CommandLine& command_line = *base::CommandLine::ForCurrentProcess();
#if !defined(OFFICIAL_BUILD)
  if (const base::FilePath file = command_line.GetSwitchValuePath(kTestOpenerSwitch); !file.empty()) {
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                                                 base::BindOnce(&RecordOpening, file, answer.app, std::move(answer.held)), std::move(done));
    return;
  }
#endif
  // A browser with no window shows nobody a file.
  if (command_line.HasSwitch("headless")) {
    std::move(done).Run(false);
    return;
  }
  HeldDownload::Open(std::move(answer.held), answer.app, std::move(done));
}
#endif

class DownloadRulesBrowser : public DownloadRulesHook, public ConfigObserver {
 public:
  static DownloadRulesBrowser& Get() {
    static base::NoDestructor<DownloadRulesBrowser> rules;  // lives as long as the browser
    return *rules;
  }

  void Start(Profile* profile) {
    ReadTrashed(profile);
    if (started_) return;
    started_ = true;
    SetDownloadRulesHook(this);
    if (ConfigService* service = ConfigService::Get()) service->AddObserver(this);
    RulesChanged();
#if BUILDFLAG(IS_MAC)
    const int day = TestDaySeconds();
    // Once when the start has settled, then every six hours: a sweep that is more than two days after the one before moves nothing.
    first_sweep_.Start(FROM_HERE, day ? base::Seconds(day) / 2 : base::Minutes(1), base::BindOnce(&DownloadRulesBrowser::Sweep, base::Unretained(this)));
    sweeps_.Start(FROM_HERE, day ? base::Seconds(day) / 2 : base::Hours(6), base::BindRepeating(&DownloadRulesBrowser::Sweep, base::Unretained(this)));
#endif
  }

  std::string TrashedBy(Profile* profile, const std::string& guid) const {
    // A private window's Profile has the path of the regular one.
    if (!profile->IsRegularProfile()) return std::string();
    const auto found = trashed_.find(profile->GetPath());
    if (found == trashed_.end()) return std::string();
    for (const TrashedDownload& entry : found->second) {
      if (entry.guid == guid) return entry.rule_id;
    }
    return std::string();
  }

  const std::string& open_status() const { return open_status_.text(); }

  // ConfigObserver:
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override {
    if (file == config::kDownloadsFileName) RulesChanged();
  }

  // DownloadRulesHook:
  bool Apply(download::DownloadItem* item, const base::FilePath& directory, const base::FilePath& file_name, bool folder_managed, Applied done) override {
    item->RemoveUserData(kRuleDataKey);
    Profile* profile = ProfileOf(item);
    if (!profile || !profile->IsRegularProfile()) return false;
    // An extension's own download keeps the name and folder the extension asks for, and an extension being installed is not a file of the person's.
    if (item->GetDownloadSource() == download::DownloadSource::EXTENSION_API || download_crx_util::IsTrustedExtensionDownload(profile, *item) ||
        file_name.MatchesExtension(FILE_PATH_LITERAL(".crx"))) {
      return false;
    }
    config::DownloadsResolved rules = CurrentRules();
    if (rules.rules.empty()) return false;
    DownloadTargetRequest request;
    request.subject = SubjectOf(item, profile, file_name);
    request.places = PlacesNow();
    const std::optional<config::DownloadPlan> plan = config::PlanDownload(rules, request.subject, request.places);
    if (!plan) return false;
#if BUILDFLAG(IS_MAC)
    // Asked of the rule: a plan that waits for a system folder is empty here.
    const bool opens = std::ranges::any_of(rules.rules, [&plan](const config::DownloadRule& rule) { return rule.id == plan->rule_id && !rule.open_with.empty(); });
#endif
    request.rules = std::move(rules);
    request.folder_inputs.os = ThisOs();
    request.folder_inputs.home = request.places.home;
    request.folder_inputs.config_folder = request.places.config_folder;
    base::FilePath data_folder;
    if (base::PathService::Get(chrome::DIR_USER_DATA, &data_folder)) request.folder_inputs.data_folder = data_folder.AsUTF8Unsafe();
    request.directory = directory;
    request.file_name = file_name;
    request.folder_managed = folder_managed;
    DownloadStart start;
#if BUILDFLAG(IS_MAC)
    if (opens) {
      start.places = request.places;
      start.by_program = MayBeByProgram(item);
      start.programs_quiet = programs_.Quiet();
    }
#endif
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&DecideOnDisk, std::move(request)),
        base::BindOnce(&DownloadRulesBrowser::Decided, weak_.GetWeakPtr(), profile->GetWeakPtr(), item->GetGuid(), directory, file_name, std::move(start), std::move(done)));
    return true;
  }

  bool Recheck(download::DownloadItem* item, Rechecked done) override {
    RuleData* data = DataOf(item);
    Profile* profile = ProfileOf(item);
    if (!data || !profile || data->plan.destination.real_path.empty()) return false;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce([](config::DownloadPlan plan) {
          std::string notice;
          RecheckDownloadFolder(std::move(plan), &notice);
          return notice;
        }, data->plan),
        base::BindOnce(&DownloadRulesBrowser::Rechecked_, weak_.GetWeakPtr(), profile->GetWeakPtr(), item->GetGuid(), data->default_directory, data->default_name,
                       std::move(done)));
    return true;
  }

  void Overridden(download::DownloadItem* item) override { item->RemoveUserData(kRuleDataKey); }

  void Completed(Profile* profile, download::DownloadItem* item) {
    RuleData* data = DataOf(item);
    if (!data || !profile->IsRegularProfile()) return;
#if BUILDFLAG(IS_MAC)
    const config::DownloadPlan plan = data->plan;
    FinishedDownload finished;
    finished.folder = data->directory;
    const DownloadStart start = data->start;
#endif
    item->RemoveUserData(kRuleDataKey);
#if BUILDFLAG(IS_MAC)
    // A place chosen in the Save panel is the person's, not the rule's.
    const bool person_placed = item->GetTargetDisposition() == download::DownloadItem::TARGET_DISPOSITION_PROMPT;
    // Chromium may have opened it itself just now ("Always open files of this type"): once is enough.
    const bool opens = !plan.open_with.empty() && !item->GetAutoOpened() && !item->GetOpened();
    const bool cleans = plan.clean_after_days > 0 && !person_placed;
    if (!opens && !cleans) return;
    finished.file = item->GetTargetFilePath();
    finished.sha256 = item->GetHash();
    finished.size = item->GetReceivedBytes();
    if (opens) StartOpening(profile, item, plan, finished, person_placed, start);
    if (!cleans) return;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&RecordOnDisk, plan, std::move(finished), StoreOf(profile), item->GetGuid(), CleanupNowMs()),
        base::BindOnce(&DownloadRulesBrowser::Recorded, weak_.GetWeakPtr(), profile->GetWeakPtr()));
#endif
  }

 private:
  friend class base::NoDestructor<DownloadRulesBrowser>;

  void RulesChanged() {
    config::DownloadsResolved rules = CurrentRules();
#if BUILDFLAG(IS_MAC)
    programs_.Set(std::ranges::any_of(rules.rules, [](const config::DownloadRule& rule) { return !rule.open_with.empty(); }));
#endif
    SetDownloadCleanupRules(std::move(rules));
  }

  DownloadRulesBrowser() = default;
  ~DownloadRulesBrowser() override = default;

  static Profile* ProfileOf(download::DownloadItem* item) {
    content::BrowserContext* context = content::DownloadItemUtils::GetBrowserContext(item);
    return context ? Profile::FromBrowserContext(context) : nullptr;
  }

  static download::DownloadItem* ItemOf(Profile* profile, const std::string& guid) {
    return profile ? profile->GetDownloadManager()->GetDownloadByGuid(guid) : nullptr;
  }

  static base::FilePath StoreOf(Profile* profile) { return profile->GetPath().AppendASCII(kDownloadCleanupFileName); }

  void ReadTrashed(Profile* profile) {
    if (!profile->IsRegularProfile() || !trashed_.try_emplace(profile->GetPath()).second) return;
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&ReadTrashedDownloads, StoreOf(profile)),
        base::BindOnce(&DownloadRulesBrowser::Trashed, weak_.GetWeakPtr(), profile->GetPath()));
  }

  void Trashed(const base::FilePath& profile, std::vector<TrashedDownload> trashed) { trashed_[profile] = std::move(trashed); }

#if BUILDFLAG(IS_MAC)
  void Sweep() {
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) return;
    // With no rules too: a move that was not finished still gets its mark. With no records nothing is written.
    for (Profile* profile : manager->GetLoadedProfiles()) {
      if (!profile->IsRegularProfile()) continue;
      base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
          base::BindOnce(&SweepDownloadCleanup, StoreOf(profile), CleanupNowMs(), base::BindRepeating(&TrashOne)),
          base::BindOnce(&DownloadRulesBrowser::Swept, weak_.GetWeakPtr(), profile->GetWeakPtr()));
    }
  }

  void Swept(base::WeakPtr<Profile> profile, CleanupOutcome outcome) {
    if (!profile) return;
    trashed_[profile->GetPath()] = std::move(outcome.trashed);
    if (outcome.moved.empty()) return;
    std::string text = "Moved to the Trash: " + outcome.moved.front();
    if (outcome.moved.size() > 1) text += " and " + base::NumberToString(outcome.moved.size() - 1) + " more";
    Say(profile.get(), text);
  }

  void Recorded(base::WeakPtr<Profile> profile, const std::string& notice) { Say(profile.get(), notice); }

  // The download is complete and its verdict is final. Every refusal that costs nothing comes first, then whether the file is on a local volume, then a place among the
  // few that are opened, then the addresses are looked up, and only then is the file read. It is opened, or a notice says why not.
  void StartOpening(Profile* profile, download::DownloadItem* item, const config::DownloadPlan& plan, FinishedDownload finished, bool person_placed,
                    const DownloadStart& start) {
    OpenRequest request;
    request.ticket.rule_id = plan.rule_id;
    request.ticket.rule_file = plan.rule_file;
    request.ticket.guid = item->GetGuid();
    request.ticket.file = finished.file;
    request.ticket.number = open_status_.Start();
    request.plan = plan;
    request.places = start.places;
    if (person_placed) finished.folder.clear();
    config::DownloadOpenFacts& facts = request.facts;
    facts.file_path = finished.file.AsUTF8Unsafe();
    facts.off_the_record = !profile->IsRegularProfile();
    facts.completed = item->GetState() == download::DownloadItem::COMPLETE;
    facts.danger = DangerOf(item);
    facts.security = item->IsInsecure() || item->GetInsecureDownloadStatus() != download::DownloadItem::InsecureDownloadStatus::SAFE ? config::DownloadSecurity::kInsecure
                                                                                                                                     : config::DownloadSecurity::kSecure;
    request.urls = item->GetUrlChain();
    facts.every_hop_secure = !request.urls.empty() && std::ranges::all_of(request.urls, [](const GURL& url) { return url.is_valid() && url.SchemeIs(url::kHttpsScheme); });
    facts.type_opens_by_itself = safe_browsing::FileTypePolicies::GetInstance()->IsAllowedToOpenAutomatically(finished.file);
    facts.programs_allowed = ScriptRunner::Get().allowed();
    facts.user_gesture = item->HasUserGesture();
    facts.by_program = start.by_program;
    facts.programs_quiet = start.programs_quiet;
    facts.interrupted = item->GetLastReason() != download::DOWNLOAD_INTERRUPT_REASON_NONE;  // stays with the item when it goes on
    facts.from_service_worker = item->CrescentMayBeFromServiceWorker();
    std::string refusal = config::EarlyDownloadOpenRefusal(plan.open_with, facts, request.places, /*looked_up=*/false);
    if (refusal.empty() && finished.size > kMaxRecordedDownloadBytes) refusal = kDownloadTooLargeToOpen;
    if (!refusal.empty()) {
      NotOpened(profile, request.ticket, refusal);
      return;
    }
    request.finished = std::move(finished);
    // A network volume whose server does not answer keeps this question for ever. It holds one thread of the pool then, no place, and not the end of the browser.
    const base::FilePath file = request.finished.file;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN}, base::BindOnce(&IsOnLocalVolume, file),
        base::BindOnce(&DownloadRulesBrowser::VolumeKnown, weak_.GetWeakPtr(), profile->GetWeakPtr(), std::move(request)));
  }

  void VolumeKnown(base::WeakPtr<Profile> weak_profile, OpenRequest request, bool local) {
    Profile* profile = weak_profile.get();
    if (IsEnding(profile)) return;
    request.facts.local_volume = local;
    std::string refusal = local ? "" : config::kDownloadNotOnLocalVolume;
    if (refusal.empty() && !open_limit_.Reserve(OpenClockMs())) {
      refusal = "rules open at most " + base::NumberToString(config::kMaxDownloadsOpened) + " files a minute";
    }
    if (!refusal.empty()) {
      NotOpened(profile, request.ticket, refusal);
      return;
    }
    // From here on the download has a place in open_limit_, and every way out gives it back or uses it.
    const std::vector<GURL> urls = request.urls;
    auto looked_up = base::BindOnce(&DownloadRulesBrowser::AddressesLookedUp, weak_.GetWeakPtr(), std::move(weak_profile), std::move(request));
    if (const auto lists = ListsOf(profile)) {
      lists->CrescentProveDownloadUrlsUnlisted(urls, std::move(looked_up));
    } else {
      std::move(looked_up).Run(0);
    }
  }

  void AddressesLookedUp(base::WeakPtr<Profile> profile, OpenRequest request, uint64_t list) {
    request.ticket.list = list;
    request.facts.url_check_passed = list != 0;
    const std::string refusal = config::EarlyDownloadOpenRefusal(request.plan.open_with, request.facts, request.places, /*looked_up=*/true);
    if (IsEnding(profile.get()) || !refusal.empty()) {
      open_limit_.Release();
      NotOpened(profile.get(), request.ticket, refusal);
      return;
    }
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&LookToOpen, std::move(request)), base::BindOnce(&DownloadRulesBrowser::LookedToOpen, weak_.GetWeakPtr(), std::move(profile)));
  }

  // Reading a large file takes a while. What the person, Safe Browsing or a switch may have changed meanwhile is asked again, with nothing between this and the opening.
  std::string LateRefusal(Profile* profile, const OpenAnswer& answer) {
    config::DownloadOpenLastFacts facts;
    if (download::DownloadItem* item = ItemOf(profile, answer.ticket.guid)) {
      facts.in_downloads = item->GetState() == download::DownloadItem::COMPLETE && item->GetTargetFilePath() == answer.ticket.file && !item->GetFileExternallyRemoved() &&
                           DangerOf(item) == config::DownloadDanger::kNotDangerous;
      facts.opened = item->GetOpened() || item->GetAutoOpened();
    }
    const auto lists = ListsOf(profile);
    facts.list_in_force = lists && lists->CrescentIsDownloadListInForce(answer.ticket.list);
    facts.programs_allowed = ScriptRunner::Get().allowed();
    return config::LateDownloadOpenRefusal(facts, answer.named_app);
  }

  void LookedToOpen(base::WeakPtr<Profile> profile, OpenAnswer answer) {
    const bool ending = IsEnding(profile.get());
    const std::string refusal = ending || !answer.refusal.empty() ? answer.refusal : LateRefusal(profile.get(), answer);
    if (ending || !refusal.empty()) {
      open_limit_.Release();
      NotOpened(profile.get(), answer.ticket, refusal);
      return;
    }
    open_limit_.Opened(OpenClockMs());
    const OpenTicket ticket = answer.ticket;
    OpenNow(std::move(answer), base::BindOnce(&DownloadRulesBrowser::Opened, weak_.GetWeakPtr(), std::move(profile), ticket));
  }

  // What macOS answered, any time later.
  void Opened(base::WeakPtr<Profile> profile, const OpenTicket& ticket, bool opened) {
    if (IsEnding(profile.get())) return;
    if (opened) {
      open_status_.Opened(ticket.number);
    } else {
      NotOpened(profile.get(), ticket, "macOS did not open it");
    }
  }

  void NotOpened(Profile* profile, const OpenTicket& ticket, const std::string& refusal) {
    if (IsEnding(profile)) return;
    LOG(WARNING) << "Crescent download rules: " << ticket.rule_id << ": not opened: " << refusal;
    open_status_.Refused(ticket.number, ticket.rule_file + ": rule " + ticket.rule_id + " did not open the last file: " + refusal);
    Say(profile, "Download rule " + ticket.rule_id + ": not opened: " + refusal);
  }
#endif

  void Decided(base::WeakPtr<Profile> profile, const std::string& guid, const base::FilePath& directory, const base::FilePath& file_name, DownloadStart start,
               Applied done, DownloadTarget target) {
    const bool placed = target.folder_set || target.name_set;
    if (download::DownloadItem* item = ItemOf(profile.get(), guid); item && target.plan && (placed || !target.plan->open_with.empty())) {
      auto data = std::make_unique<RuleData>();
      data->plan = *target.plan;
      if (!placed) data->plan.clean_after_days = 0;  // a rule cleans up only what it placed
      data->start = std::move(start);
      data->directory = target.directory;
      data->default_directory = directory;
      data->default_name = file_name;
      item->SetUserData(kRuleDataKey, std::move(data));
    }
    Say(profile.get(), target.notice);
    std::move(done).Run(target.directory, target.file_name, target.folder_set, target.name_set);
  }

  void Rechecked_(base::WeakPtr<Profile> profile, const std::string& guid, const base::FilePath& directory, const base::FilePath& file_name, Rechecked done,
                  const std::string& notice) {
    if (notice.empty()) {
      std::move(done).Run(base::FilePath(), base::FilePath());
      return;
    }
    if (download::DownloadItem* item = ItemOf(profile.get(), guid)) item->RemoveUserData(kRuleDataKey);
    Say(profile.get(), notice);
    std::move(done).Run(directory, file_name);
  }

  bool started_ = false;
  config::DownloadOpenStatus open_status_;  // DownloadOpenStatusLine
  std::map<base::FilePath, std::vector<TrashedDownload>> trashed_;  // by Profile
#if BUILDFLAG(IS_MAC)
  base::OneShotTimer first_sweep_;
  base::RepeatingTimer sweeps_;
  config::DownloadOpenLimit open_limit_;  // of every Profile together
  ProgramWatch programs_;
#endif
  base::WeakPtrFactory<DownloadRulesBrowser> weak_{this};
};

}  // namespace

void EnsureDownloadRules(Profile* profile) {
  DownloadRulesBrowser::Get().Start(profile);
}

std::string DownloadTrashedByRule(Profile* profile, const std::string& guid) {
  return DownloadRulesBrowser::Get().TrashedBy(profile, guid);
}

std::string DownloadOpenStatusLine() {
  return DownloadRulesBrowser::Get().open_status();
}

void DownloadRulesFinished(Profile* profile, download::DownloadItem* item) {
  DownloadRulesBrowser::Get().Completed(profile, item);
}

}  // namespace crescent
