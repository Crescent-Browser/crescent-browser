// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/crash_note.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/process/process.h"
#include "base/strings/utf_string_conversions.h"
#include "base/system/sys_info.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/sequenced_task_runner_helpers.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "base/version_info/version_info.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/sessions/exit_type_service.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/desktop_browser_window_capabilities.h"
#include "chrome/browser/ui/select_file_policy/chrome_select_file_policy.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/pref_names.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/crash/core/app/crashpad.h"
#include "components/metrics/clean_exit_beacon.h"
#include "components/metrics/metrics_service.h"
#include "components/prefs/pref_service.h"
#include "crescent/config_service.h"
#include "crescent/crash_note_files.h"
#include "crescent/safe_mode.h"
#include "crescent/subtle_scroll.h"
#include "crescent/superboost_service.h"
#include "crescent/user_file_save.h"
#include "crescent/workspace_prefs.h"
#include "native/core/config/crash_note.h"
#include "native/core/config/crash_note_presses.h"
#include "native/core/config/loader.h"
#include "ui/base/base_window.h"
#include "ui/base/clipboard/clipboard_buffer.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/base/interaction/element_identifier.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/dialog_model.h"
#include "ui/color/color_id.h"
#include "ui/color/color_variant.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/text_constants.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/bubble/bubble_dialog_model_host.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

#if BUILDFLAG(IS_MAC)
#include "base/strings/string_number_conversions.h"
#include "crescent/updater/updater_install_mac.h"
#endif
#if !BUILDFLAG(IS_WIN)
#include "crescent/mods_engine.h"
#include "crescent/mods_service.h"
#include "native/core/config/config_history.h"
#include "native/core/config/history_page.h"
#endif

namespace crescent {

namespace {

constexpr int kNoteWidth = 600;
constexpr int kNoteHeight = 300;
// A folder on a server that does not answer must not keep the note from opening: after this long it opens without what the disk would have said.
constexpr base::TimeDelta kDiskWait = base::Seconds(3);

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kCrashNoteField);

// ---- The facts ----

std::optional<config::CrashNoteTime> NoteTime(base::Time time) {
  base::Time::Exploded parts = {};
  time.LocalExplode(&parts);
  if (!parts.HasValidValues()) return std::nullopt;
  config::CrashNoteTime out;
  out.year = parts.year;
  out.month = parts.month;
  out.day = parts.day_of_month;
  out.hour = parts.hour;
  out.minute = parts.minute;
  return out;
}

// What changed in the config folder before the last stop, the newest first: from the history of the config folder (crescent/config_history.h), which is on the disk and is only read here. So it
// is there in safe mode too. "Not known" where none is kept: on Windows, and in a run on the person's own folder with a data folder of its own.
std::optional<std::vector<config::CrashNoteChange>> ChangesBeforeThisStart(const base::FilePath& user_data, base::Time started) {
#if BUILDFLAG(IS_WIN)
  return std::nullopt;
#else
  if (user_data.empty() || started.is_null()) return std::nullopt;
  return config::ChangesBeforeStart(config::ReadHistory(user_data.value()), static_cast<int64_t>(started.ToTimeT()),
                                    [](int64_t at) { return NoteTime(base::Time::FromTimeT(static_cast<time_t>(at))).value_or(config::CrashNoteTime()); });
#endif
}

// What the disk says. Read on a thread that may wait.
struct DiskFacts {
  DiskFacts();
  DiskFacts(DiskFacts&&);
  DiskFacts& operator=(DiskFacts&&);
  ~DiskFacts();
  std::optional<std::vector<base::Time>> crash_times;
  bool crash_times_complete = true;
  base::Time started;  // null when the system does not say
  std::optional<std::vector<config::CrashNoteChange>> changes;
};
DiskFacts::DiskFacts() = default;
DiskFacts::DiskFacts(DiskFacts&&) = default;
DiskFacts& DiskFacts::operator=(DiskFacts&&) = default;
DiskFacts::~DiskFacts() = default;

// Where the crash reporter of this browser keeps its files, as it says itself: on Windows a policy, the environment or --user-data-dir can put them elsewhere than
// chrome::DIR_CRASH_DUMPS. Known since the start, so nothing is waited for. Empty when no crash reporter runs.
base::FilePath CrashFolder() { return crash_reporter::GetCrashpadDatabasePath().value_or(base::FilePath()); }

base::FilePath UserDataFolder() {
  const ProfileManager* const manager = g_browser_process->profile_manager();
  return manager ? manager->user_data_dir() : base::FilePath();
}

DiskFacts ReadDisk(const base::FilePath& crash_folder, const base::FilePath& user_data) {
  DiskFacts facts;
  facts.crash_times = CrashFileTimes(crash_folder, facts.crash_times_complete);
  facts.started = base::Process::Current().CreationTime();
  facts.changes = ChangesBeforeThisStart(user_data, facts.started);
  return facts;
}

std::vector<Profile*> RegularProfiles() {
  std::vector<Profile*> profiles;
  ProfileManager* const manager = g_browser_process->profile_manager();
  if (!manager) return profiles;
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (profile && profile->IsRegularProfile()) profiles.push_back(profile);
  }
  return profiles;
}

static_assert(static_cast<int>(metrics::BeaconFileState::kReadable) == kLastRunRecordRead);

// The run before this one, for the whole app: Chromium writes "not clean" at the start and "clean" at a normal end. Without a record that it can read it says "clean" too, so
// that word counts only with one (SafeModeSession::last_run_on_record). A Profile's own mark is no answer here: it stays until
// its bubble is answered, also through a later run that ended well (SessionToRestore).
std::optional<bool> StoppedUnexpectedly() {
  const metrics::MetricsService* const service = g_browser_process->metrics_service();
  if (!service) return std::nullopt;
  if (!service->WasLastShutdownClean()) return true;
  if (!SafeModeNow().last_run_on_record) return std::nullopt;
  return false;
}

// Whether a Profile still waits for the answer to its bubble.
bool SessionToRestore(const std::vector<Profile*>& profiles) {
  return std::any_of(profiles.begin(), profiles.end(), [](Profile* profile) {
    const ExitTypeService* const service = ExitTypeService::GetInstanceForProfile(profile);
    return service && service->waiting_for_user_to_ack_crash();
  });
}

void AddConfigFacts(config::CrashNoteFacts& facts) {
  const ConfigService* const service = ConfigService::Get();
  if (!service || !service->loaded() || SafeModeNow().on) return;
  std::vector<config::CrashNoteProblem> problems;
  for (const config::FileStatus& status : service->statuses()) {
    config::CrashNoteProblem problem;
    problem.file = status.name;
    switch (status.state) {
      case config::FileState::kError:
        problem.kind = config::CrashNoteProblem::Kind::kMistake;  // its place alone: the message can quote the file
        problem.line = status.error.line;
        problem.column = status.error.column;
        break;
      case config::FileState::kUnreadable: problem.kind = config::CrashNoteProblem::Kind::kUnreadable; break;
      case config::FileState::kTooLarge: problem.kind = config::CrashNoteProblem::Kind::kTooLarge; break;
      case config::FileState::kOk:
      case config::FileState::kMissing:
      case config::FileState::kSymlink: continue;
    }
    problems.push_back(std::move(problem));
  }
  facts.problems = std::move(problems);
  for (const config::ThemeStatus& theme : service->themes()) {
    if (theme.user && !theme.error.empty()) ++facts.theme_problems;
  }
  int hooks = 0;
  for (const config::HookEventStatus& event : service->hooks_status().events) {
    hooks += static_cast<int>(std::count_if(event.hooks.begin(), event.hooks.end(), [](const config::HookEntry& hook) { return hook.skipped.empty(); }));
  }
  facts.hooks = hooks;
}

void AddProfileFacts(const std::vector<Profile*>& profiles, config::CrashNoteFacts& facts) {
  if (SafeModeNow().on) return;  // none of them is loaded
  // The SuperBoosts are the config folder's, the same in every Profile. Which mods are on is each Profile's own: a mod that is on in one counts.
  for (Profile* profile : profiles) {
    SuperBoostService* const boosts = SuperBoostService::Get(profile);
    if (!boosts || !boosts->engine()->has_read()) continue;
    const std::shared_ptr<const SuperBoostSnapshot> snapshot = boosts->engine()->snapshot();
    if (!snapshot) continue;
    facts.boosts = static_cast<int>(std::count_if(snapshot->boosts.begin(), snapshot->boosts.end(), [](const SuperBoostEntry& boost) { return boost.file.enabled; }));
    break;
  }
#if BUILDFLAG(IS_WIN)
  facts.mods = 0;  // there are none on Windows
#else
  std::vector<std::optional<std::set<std::string>>> on;
  for (Profile* profile : profiles) {
    ModsService* const mods = ModsService::Get(profile);
    if (!mods) continue;  // this one can have none
    on.emplace_back();
    if (!mods->engine() || !mods->engine()->has_scan() || !mods->engine()->scan_problem().empty()) continue;  // it has not read its mods yet, or could not the last time
    on.back().emplace();
    for (const ModStatus& status : mods->engine()->Statuses()) {
      if (status.on) on.back()->insert(status.id);
    }
  }
  facts.mods = config::CrashNoteModsOn(on);  // a number: an id can be the name of a person or a company
#endif
}

// Everything that this thread knows. A fact that has no answer stays "not known".
config::CrashNoteFacts ReadBrowser() {
  config::CrashNoteFacts facts;
  const std::vector<Profile*> profiles = RegularProfiles();
  facts.stopped_unexpectedly = StoppedUnexpectedly();
  facts.session_to_restore = SessionToRestore(profiles);
#if BUILDFLAG(IS_MAC)
  // As the updater reads them. Only a release has its own two: in a development build the version is Chromium's and there is no build.
  const updater::RunningApp app = updater::DescribeRunningApp();
  if (app.version != version_info::GetVersionNumber()) facts.version = app.version;
  if (app.update_build > 0) facts.build = base::NumberToString(app.update_build);
#endif
  facts.chromium = std::string(version_info::GetVersionNumber());
  facts.system = base::SysInfo::OperatingSystemName();
  facts.system_version = base::SysInfo::OperatingSystemVersion();
  facts.architecture = base::SysInfo::OperatingSystemArchitecture();
  facts.now = NoteTime(base::Time::Now());
  facts.early_stops = SafeModeNow().early_exits;
  facts.safe_mode = SafeModeNow().on;
  facts.safe_mode_reason = SafeModeNow().reason;
  AddConfigFacts(facts);
  AddProfileFacts(profiles, facts);
  if (const PrefService* const local_state = g_browser_process->local_state()) facts.programs = local_state->GetBoolean(kProgramsAllowedPref);
  const base::FilePath home = base::GetHomeDir();
  facts.home = home.AsUTF8Unsafe();
#if BUILDFLAG(IS_MAC)
  // Named, and not looked into: other apps' reports are in there, and the system may ask the person before it lets an app list it.
  facts.system_reports = home.Append("Library").Append("Logs").Append("DiagnosticReports").AsUTF8Unsafe();
#endif
  return facts;
}

void AddDiskFacts(const DiskFacts& disk, config::CrashNoteFacts& facts) {
  facts.changes = disk.changes;
  if (!disk.crash_times) return;
  std::vector<config::CrashNoteTime> times;
  for (const base::Time time : *disk.crash_times) times.push_back(NoteTime(time).value_or(config::CrashNoteTime()));
  facts.crash_files = std::move(times);
  facts.crash_files_incomplete = !disk.crash_times_complete;
  facts.crash_files_old = !disk.crash_times->empty() && !disk.started.is_null() &&
                          config::CrashFilesAreOld(static_cast<int64_t>(disk.crash_times->front().ToTimeT()), static_cast<int64_t>(disk.started.ToTimeT()));
}

// ---- Save… ----

enum class SaveResult { kSaved, kFailed, kCancelled };

// The Save panel, and the one file it writes: the person's choice, readable by them alone. It owns itself until the panel has an answer, so the note may close meanwhile.
class CrashNoteSaver final : public ui::SelectFileDialog::Listener {
 public:
  using Done = base::OnceCallback<void(SaveResult)>;

  static void Start(const base::FilePath& folder, std::string text, gfx::NativeWindow parent, Done done) {
    auto* saver = new CrashNoteSaver(std::move(text), std::move(done));
    if (!saver->dialog_) {
      saver->Finish(SaveResult::kFailed);
      return;
    }
    ui::SelectFileDialog::FileTypeInfo type;
    type.extensions = {{FILE_PATH_LITERAL("txt")}};
    type.include_all_files = false;
    saver->dialog_->SelectFile(ui::SelectFileDialog::SELECT_SAVEAS_FILE, u"Save Crash Note", folder.AppendASCII("Crescent crash note.txt"), &type, 1, FILE_PATH_LITERAL("txt"),
                               parent);
  }

  CrashNoteSaver(const CrashNoteSaver&) = delete;
  CrashNoteSaver& operator=(const CrashNoteSaver&) = delete;

  // ui::SelectFileDialog::Listener:
  void FileSelected(const ui::SelectedFileInfo& file, int) override {
    // A save that the person confirmed finishes even when the browser is quitting.
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
        base::BindOnce([](base::FilePath path, std::string text) { return SaveToUserPath(path, text) ? SaveResult::kSaved : SaveResult::kFailed; }, file.file_path, std::move(text_)),
        base::BindOnce(&CrashNoteSaver::Finish, base::Unretained(this)));
  }
  void FileSelectionCanceled() override { Finish(SaveResult::kCancelled); }

 private:
  friend class base::DeleteHelper<CrashNoteSaver>;
  CrashNoteSaver(std::string text, Done done);
  ~CrashNoteSaver() override;

  void Finish(SaveResult result) {
    std::move(done_).Run(result);
    // Not here: the panel can be the caller, and on Linux (GTK) it uses itself after this. The saver holds it.
    base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, this);
  }

  std::string text_;
  Done done_;
  scoped_refptr<ui::SelectFileDialog> dialog_;
};

// The policy is given no page: a page can go away while the panel is open, and the Profile's own rule is asked before the panel is (CrashNoteView::Save).
CrashNoteSaver::CrashNoteSaver(std::string text, Done done)
    : text_(std::move(text)), done_(std::move(done)), dialog_(ui::SelectFileDialog::Create(this, std::make_unique<ChromeSelectFilePolicy>(nullptr))) {}
CrashNoteSaver::~CrashNoteSaver() {
  if (dialog_) dialog_->ListenerDestroyed();
}

bool MaySaveFiles(const PrefService* profile_prefs) {
  const PrefService::Preference* const allowed = profile_prefs ? profile_prefs->FindPreference(prefs::kAllowFileSelectionDialogs) : nullptr;
  return !allowed || !allowed->GetValue()->is_bool() || allowed->GetValue()->GetBool();
}

// ---- The dialog ----

class CrashNoteView : public views::View {
  METADATA_HEADER(CrashNoteView, views::View)

 public:
  CrashNoteView(base::WeakPtr<BrowserWindowInterface> browser, std::string note, base::FilePath crash_folder);
  CrashNoteView(const CrashNoteView&) = delete;
  CrashNoteView& operator=(const CrashNoteView&) = delete;
  ~CrashNoteView() override;

  // The box of text. It takes the focus, so that it opens at its top.
  views::View* box() { return box_; }

 private:
  void Copy();
  void Save();
  void Saved(SaveResult result);
  void ShowCrashFiles();
  void CrashFilesShown(platform_util::OpenOperationResult result);
  void Say(const std::u16string& text);

  base::WeakPtr<BrowserWindowInterface> browser_;
  const std::string note_;
  const base::FilePath crash_folder_;
  raw_ptr<views::View> box_ = nullptr;
  raw_ptr<views::Button> save_ = nullptr;
  raw_ptr<views::Label> said_ = nullptr;
  base::WeakPtrFactory<CrashNoteView> weak_{this};
};

CrashNoteView::CrashNoteView(base::WeakPtr<BrowserWindowInterface> browser, std::string note, base::FilePath crash_folder)
    : browser_(std::move(browser)), note_(std::move(note)), crash_folder_(std::move(crash_folder)) {
  SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 10));

  // At most config::kCrashNoteMaxBytes, so one label holds it (Chromium cuts a label at 10,000 characters).
  auto text = std::make_unique<views::Label>(base::UTF8ToUTF16(note_));
  text->SetFontList(gfx::FontList(std::vector<std::string>{"Menlo", "Consolas", "DejaVu Sans Mono", "monospace"}, gfx::Font::NORMAL, 12, gfx::Font::Weight::NORMAL));
  text->SetMultiLine(true);
  text->SetAllowCharacterBreak(true);
  text->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  text->SetVerticalAlignment(gfx::ALIGN_TOP);
  text->SetMaximumWidth(kNoteWidth - 32);
  text->SetSelectable(true);
  auto inside = std::make_unique<views::View>();
  inside->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(8, 8)));
  inside->AddChildView(std::move(text));
  auto* scroll = AddChildView(std::make_unique<views::ScrollView>());
  UseSubtleScrollBars(scroll, ui::ColorVariant(ui::kColorLabelForeground));
  scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
  scroll->SetContents(std::move(inside));
  scroll->SetPreferredSize(gfx::Size(kNoteWidth, kNoteHeight));
  scroll->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
  views::FocusRing::Install(scroll);
  scroll->GetViewAccessibility().SetName(u"Crash note");
  box_ = scroll;

  auto* row = AddChildView(std::make_unique<views::View>());
  row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 8));
  row->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&CrashNoteView::Copy, base::Unretained(this)), u"Copy"));
  save_ = row->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&CrashNoteView::Save, base::Unretained(this)), u"Save…"));
  auto* files = row->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&CrashNoteView::ShowCrashFiles, base::Unretained(this)), u"Show crash files"));
  files->SetEnabled(!crash_folder_.empty());

  said_ = AddChildView(std::make_unique<views::Label>(std::u16string()));
  said_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
}

CrashNoteView::~CrashNoteView() = default;

void CrashNoteView::Say(const std::u16string& text) {
  said_->SetText(text);
  if (!text.empty()) GetViewAccessibility().AnnouncePolitely(text);
}

void CrashNoteView::Copy() {
  {
    ui::ScopedClipboardWriter clipboard(ui::ClipboardBuffer::kCopyPaste);
    clipboard.WriteText(base::UTF8ToUTF16(note_));
  }
  Say(u"Copied");
}

void CrashNoteView::Save() {
  if (!browser_ || !GetWidget()) return;
  Profile* const profile = browser_->GetProfile();
  if (!MaySaveFiles(profile->GetPrefs())) {
    Say(u"Saving files is turned off here. Copy works.");
    return;
  }
  Say(std::u16string());
  save_->SetEnabled(false);  // one panel at a time
  const DownloadPrefs* const downloads = DownloadPrefs::FromBrowserContext(profile);
  CrashNoteSaver::Start(downloads ? downloads->SaveFilePath() : base::GetHomeDir(), note_, GetWidget()->GetNativeWindow(),
                        base::BindOnce(&CrashNoteView::Saved, weak_.GetWeakPtr()));
}

void CrashNoteView::Saved(SaveResult result) {
  save_->SetEnabled(true);
  if (result == SaveResult::kSaved) Say(u"Saved");
  else if (result == SaveResult::kFailed) Say(u"The note could not be saved there.");
}

void CrashNoteView::ShowCrashFiles() {
  if (!browser_) return;
  // The folder, in Finder or the system's file manager. Not a file in it: nothing here opens one.
  platform_util::OpenItem(browser_->GetProfile(), crash_folder_, platform_util::OPEN_FOLDER, base::BindOnce(&CrashNoteView::CrashFilesShown, weak_.GetWeakPtr()));
}

void CrashNoteView::CrashFilesShown(platform_util::OpenOperationResult result) {
  Say(result == platform_util::OPEN_SUCCEEDED ? std::u16string() : u"The folder of the crash files could not be opened.");
}

BEGIN_METADATA(CrashNoteView)
END_METADATA

// The one note that is open in this browser.
base::WeakPtr<views::Widget>& OpenNote() {
  static base::NoDestructor<base::WeakPtr<views::Widget>> open;
  return *open;
}

// Brings the open note forward. False when none is open.
bool ShowOpenNote() {
  views::Widget* const open = OpenNote().get();
  if (!open || open->IsClosed()) return false;
  open->Activate();
  return true;
}

// A window that the note was asked for in, and the widget it opens over.
using NoteWindow = std::pair<base::WeakPtr<BrowserWindowInterface>, base::WeakPtr<views::Widget>>;

// Whether the note can open there. Not in a window that is closing, also while its pages are still asked or its widget is still there, and in none once the browser quits.
bool CanShowNote(const NoteWindow& window) {
  if (browser_shutdown::HasShutdownStarted() || browser_shutdown::IsTryingToQuit()) return false;
  const auto& [browser, parent] = window;
  return browser && !browser->IsDeleteScheduled() && !browser->capabilities()->IsAttemptingToCloseBrowser() && !browser->GetTabStripModel()->closing_all() && parent && !parent->IsClosed();
}

void ShowNote(const NoteWindow& window, const DiskFacts& disk) {
  const base::FilePath crash_folder = CrashFolder();
  config::CrashNoteFacts facts = ReadBrowser();
  if (!crash_folder.empty()) facts.crash_folder = crash_folder.AsUTF8Unsafe();
  AddDiskFacts(disk, facts);
  auto view = std::make_unique<CrashNoteView>(window.first, config::CrashNoteText(facts), crash_folder);
  views::View* const box = view->box();
  auto model = ui::DialogModel::Builder()
                   .SetTitle(u"Crash note")
                   .AddParagraph(ui::DialogModelLabel(u"Crescent sends this to nobody. Read it, then give it to whomever you like."))
                   .AddCustomField(std::make_unique<views::BubbleDialogModelHost::CustomView>(std::move(view), views::BubbleDialogModelHost::FieldType::kControl, box),
                                   kCrashNoteField)
                   .SetInitiallyFocusedField(kCrashNoteField)
                   .AddOkButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Done"))
                   .Build();
  if (views::Widget* const widget = constrained_window::ShowBrowserModal(std::move(model), window.second->GetNativeWindow())) OpenNote() = widget->GetWeakPtr();
}

// From a press to the dialog, by whichever comes first, the disk's answer or the end of the wait for it. Who waits, and that there is one scan and one note, is
// config::CrashNotePresses. It lives as long as the browser, so its callbacks need no owner.
class NoteOpener {
 public:
  NoteOpener();
  NoteOpener(const NoteOpener&) = delete;
  NoteOpener& operator=(const NoteOpener&) = delete;
  ~NoteOpener();

  static NoteOpener& Get() {
    static base::NoDestructor<NoteOpener> opener;
    return *opener;
  }

  void Press(NoteWindow window) {
    const bool scan = presses_.Press(std::move(window));
    if (!wait_.IsRunning()) wait_.Start(FROM_HERE, kDiskWait, base::BindOnce(&NoteOpener::Open, base::Unretained(this), DiskFacts()));
    if (!scan) return;
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
                                                 base::BindOnce(&ReadDisk, CrashFolder(), UserDataFolder()), base::BindOnce(&NoteOpener::DiskRead, base::Unretained(this)));
  }

 private:
  void DiskRead(DiskFacts disk) {
    presses_.ScanEnded();
    Open(std::move(disk));
  }
  void Open(DiskFacts disk) {
    wait_.Stop();
    const std::optional<NoteWindow> window = presses_.Take(&CanShowNote);
    if (window) ShowNote(*window, disk);
  }

  config::CrashNotePresses<NoteWindow> presses_;
  base::OneShotTimer wait_;
};

NoteOpener::NoteOpener() = default;
NoteOpener::~NoteOpener() = default;

}  // namespace

void OpenCrashNote(base::WeakPtr<BrowserWindowInterface> browser) {
  if (!browser || !browser->GetWindow()) return;
  views::Widget* const window = views::Widget::GetWidgetForNativeWindow(browser->GetWindow()->GetNativeWindow());
  if (window) OpenCrashNoteOver(browser, window->GetWeakPtr());
}

void OpenCrashNoteOver(base::WeakPtr<BrowserWindowInterface> browser, base::WeakPtr<views::Widget> parent) {
  if (!browser || !parent || ShowOpenNote()) return;
  NoteOpener::Get().Press({std::move(browser), std::move(parent)});
}

}  // namespace crescent
