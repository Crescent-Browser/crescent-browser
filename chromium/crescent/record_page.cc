// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/record_page.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/strings/strcat.h"
#include "build/build_config.h"
#include "ui/menus/simple_menu_model.h"

#if BUILDFLAG(IS_MAC)
#include <copyfile.h>
#include <sys/stat.h>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/permissions/system/system_media_capture_permissions_mac.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/select_file_policy/chrome_select_file_policy.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "crescent/desktop_picture.h"
#include "crescent/notices.h"
#include "crescent/page_capture.h"
#include "crescent/page_capture_policy.h"
#include "crescent/page_recording_policy.h"
#include "crescent/page_recording_service.h"
#include "crescent/record_page_indicator.h"
#include "crescent/record_page_prefs.h"
#include "crescent/record_setup_card.h"
#include "ui/base/accelerators/menu_label_accelerator_util.h"
#include "ui/base/base_window.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/shell_dialogs/selected_file_info.h"
#endif

namespace crescent {

std::u16string RecordPageWords(const RecordPageState& state) {
  if (state.making) return base::StrCat({u"Making the video ", base::NumberToString16(*state.making), u"%"});
  if (state.saved) return u"Recording saved";
  const int64_t seconds = state.length.InSeconds();
  const std::u16string rest = base::NumberToString16(seconds % 60);
  return base::StrCat({state.paused ? u"Paused " : state.by_script ? u"A script is recording " : u"Recording ", base::NumberToString16(seconds / 60), u":", rest.size() < 2 ? u"0" : u"", rest});
}

#if BUILDFLAG(IS_MAC)

namespace {

// The sidebar of a window may be there before the recorder is.
base::RepeatingClosureList& Listeners() {
  static base::NoDestructor<base::RepeatingClosureList> listeners;
  return *listeners;
}

using system_permission_settings::SystemPermission;
using Owner = PageRecordingService::Owner;

constexpr base::TimeDelta kTick = base::Seconds(1);
// A video that was not made because Crescent ended is made after the next start, when that has settled.
constexpr base::TimeDelta kLeftOver = base::Seconds(45);
// A saved video can be given another look for as long as it is shown.
constexpr base::TimeDelta kSavedShows = base::Minutes(10);

// A choice by its name in the prefs, and as it is shown.
struct Named {
  const char* name;
  const char16_t* title;
};
constexpr auto kBackgrounds = std::to_array<Named>({{"none", u"None"}, {"dawn", u"Dawn"}, {"dusk", u"Dusk"}, {"night", u"Night"}, {"paper", u"Paper"}, {"desktop", u"Your Desktop Picture"}, {"picture", u"Your Own Picture"}});
constexpr auto kMargins = std::to_array<Named>({{"narrow", u"Narrow Margin"}, {"medium", u"Medium Margin"}, {"wide", u"Wide Margin"}});
// The first that is not drawn by Crescent.
constexpr size_t kFirstPicture = 5;

enum Item { kStop = 1, kPause, kDelete, kPageSound, kMicrophone, kBackground, kMaking, kShow, kDone, kChoosePicture, kFrame, kBar, kFirstMargin, kFirstBackground = 100 };

PrefService* Choices() { return g_browser_process ? g_browser_process->local_state() : nullptr; }

// The window used last that can say something.
BrowserWindowInterface* SomeWindow(bool also_private = true) {
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* one) {
    if (one->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL && (also_private || !one->GetProfile()->IsOffTheRecord())) found = one;
    return !found;
  });
  return found;
}

gfx::NativeWindow NativeOf(BrowserWindowInterface* window) { return window && window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(); }

// `filmed`: the window that was filmed, if it is still there.
PageRecordingService::Video VideoWanted(BrowserWindowInterface* filmed) {
  PageRecordingService::Video video;
  // A person who waits may be explaining, or showing how long something takes.
  video.edit.cut_waits = false;
  if (const PrefService* choices = Choices()) video.look.background = RecordingBackgroundFrom(choices->GetString(kRecordBackgroundPref)).value_or(RecordingBackground::kNone);
  if (const PrefService* choices = Choices()) {
    video.look.margin = RecordingMarginFrom(choices->GetString(kRecordMarginPref)).value_or(RecordingMargin::kMedium);
    video.look.bar = choices->GetBoolean(kRecordBarPref);
  }
  // The desktop's also says whether it is dark out, which a picture of the person's own may want to know.
  if (video.look.background == RecordingBackground::kDesktop || video.look.background == RecordingBackground::kPicture) {
    video.look.desktop = AskForDesktopPicture(NativeOf(filmed ? filmed : SomeWindow()));
    video.look.picture = Choices()->GetFilePath(kRecordPicturePref);
  }
  return video;
}

void Say(const std::u16string& words) {
  if (BrowserWindowInterface* const window = SomeWindow()) ShowTextNotice(window, words);
}

// A test keeps its files together and opens no other program.
bool InATest() { return base::CommandLine::ForCurrentProcess()->HasSwitch(kCaptureDirSwitch); }

// Returns where the copy is, or nothing. Blocks.
base::FilePath CopyVideoTo(const base::FilePath& video, const base::FilePath& folder, base::Time started) {
  if (!base::CreateDirectory(folder)) return base::FilePath();
  base::Time::Exploded when;
  started.LocalExplode(&when);
  const base::FilePath to = base::GetUniquePath(folder.AppendASCII(
      base::StringPrintf("Crescent Recording %04d-%02d-%02d at %02d.%02d.%02d.mp4", when.year, when.month, when.day_of_month, when.hour, when.minute, when.second)));
  if (to.empty()) return to;
  if (base::CopyFile(video, to)) return to;
  base::DeleteFile(to);  // a part of it
  return base::FilePath();
}
// A video as it was put there. Another look takes its place only if nobody has changed it since.
struct SavedVideo {
  base::FilePath file;
  base::stat_wrapper_t info = {};
};
SavedVideo Look(base::FilePath file) {
  SavedVideo saved;
  if (!file.empty() && base::File::Lstat(file, &saved.info) == 0) saved.file = std::move(file);
  return saved;
}
// Whether it is the same file with the same in it. When it was last opened, or given a tag in Finder, does not matter.
bool IsAsItWas(const SavedVideo& before) {
  base::stat_wrapper_t now = {};
  return !before.file.empty() && base::File::Lstat(before.file, &now) == 0 && S_ISREG(now.st_mode) && now.st_dev == before.info.st_dev && now.st_ino == before.info.st_ino && now.st_size == before.info.st_size &&
         now.st_mtimespec.tv_sec == before.info.st_mtimespec.tv_sec && now.st_mtimespec.tv_nsec == before.info.st_mtimespec.tv_nsec;
}
bool InPlaceOf(const SavedVideo& before, const base::FilePath& video) {
  if (!IsAsItWas(before)) return false;
  const base::FilePath part = base::GetUniquePath(before.file.InsertBeforeExtensionASCII(" new"));
  if (part.empty()) return false;
  if (base::CopyFile(video, part)) {
    // The person's tags and comment stay with it. Without them it is still the video that was asked for.
    copyfile(before.file.value().c_str(), part.value().c_str(), nullptr, COPYFILE_XATTR);
    // The copy may have taken seconds.
    if (IsAsItWas(before) && base::ReplaceFile(part, before.file, nullptr)) return true;
  }
  base::DeleteFile(part);
  return false;
}
// The chosen folder may be on a disk that is not there now, or full. Then the usual one.
SavedVideo CopyVideo(const base::FilePath& video, const base::FilePath& folder, const base::FilePath& usual, base::Time started, const SavedVideo& before) {
  if (InPlaceOf(before, video)) return Look(before.file);
  const base::FilePath to = CopyVideoTo(video, folder, started);
  return Look(to.empty() && usual != folder ? CopyVideoTo(video, usual, started) : to);
}

const char16_t* WhyItEnded(std::string_view reason) {
  if (reason == "max_length") return u"The recording reached its longest time. ";
  if (reason == "paused_too_long") return u"The recording was paused for an hour and ended. ";
  if (reason == "disk_low") return u"The disk is almost full, so the recording ended. ";
  if (reason == "encoder_failed") return u"The recording ended too early. ";
  return u"";
}

class RecordPage : public ui::SelectFileDialog::Listener {
 public:
  RecordPage() : changed_(PageRecordingService::Get()->AddChanged(base::BindRepeating(&RecordPage::Changed, base::Unretained(this)))) {
    left_over_.Start(FROM_HERE, kLeftOver, base::BindOnce(&RecordPage::LookForLeftOvers, base::Unretained(this)));
  }

  ~RecordPage() override {
    if (picker_) picker_->ListenerDestroyed();
  }

  std::optional<RecordPageState> state() const {
    const PageRecordingService* const service = PageRecordingService::Get();
    if (!service) return std::nullopt;
    if (const auto running = service->running(); running && !running->starting) return RecordPageState{running->owner == Owner::kScript, running->paused, running->length, std::nullopt};
    if (!making_.empty()) return RecordPageState{.making = static_cast<int>(service->made(making_.front()) * 100)};
    if (last_) return RecordPageState{.saved = true};
    return std::nullopt;
  }

  // Nothing is filmed before the person has seen how it will look. Asked again while that shows, it starts.
  void SetUp(BrowserWindowInterface* browser) {
    if (StartFromRecordSetupCard(browser)) return;
    RecordSetup setup;
    setup.look = base::BindRepeating([](BrowserWindowInterface* window) {
      // With what the other choices would show.
      RecordingLook look = VideoWanted(window).look;
      look.desktop = AskForDesktopPicture(NativeOf(window));
      look.picture = Choices()->GetFilePath(kRecordPicturePref);
      return look;
    });
    setup.microphone_on = base::BindRepeating(&RecordPage::MayHearMicrophone);
    setup.toggle_microphone = base::BindRepeating(&RecordPage::ToggleMicrophone, weak_.GetWeakPtr());
    setup.choose_picture = base::BindRepeating(&RecordPage::ChoosePicture, weak_.GetWeakPtr(), /*for_next=*/true);
    setup.start = base::BindRepeating(&RecordPage::Start, weak_.GetWeakPtr());
    ShowRecordSetupCard(browser, std::move(setup));
  }

  void Start(BrowserWindowInterface* browser) {
    // One that is being made anew takes its place when it is done.
    if (making_.empty()) Dismiss();
    RecordingOptions options;
    filmed_ = options.window = browser->GetWeakPtr();
    options.longest = kRecordingLongest;
    options.sound = true;
    options.pages_sound = Choices() && Choices()->GetBoolean(kRecordPageSoundPref);
    options.microphone = MayHearMicrophone();
    options.ended = base::BindRepeating(&RecordPage::Ended, weak_.GetWeakPtr(), Folder(browser->GetProfile()));
    PageRecordingService::Get()->Start(Owner::kPerson, std::move(options), base::BindOnce([](base::DictValue answer) {
                                         const std::string* const error = answer.FindString("error");
                                         if (!error || *error == "cancelled") return;
                                         Say(*error == "disk_low"          ? u"Not recorded: the disk is too full"
                                             : *error == "capture_blocked" ? u"This page may not be recorded"
                                                                           : u"The recording did not start");
                                       }));
  }

  void Stop() {
    // What is done with the film is in Ended().
    PageRecordingService::Get()->Stop(Owner::kPerson, std::nullopt, base::DoNothing());
  }

  // The person wants it, and the system lets Crescent.
  static bool MayHearMicrophone() {
    return Choices() && Choices()->GetBoolean(kRecordMicrophonePref) && system_permission_settings::CheckSystemAudioCapturePermission() == SystemPermission::kAllowed;
  }

  void Listen() {
    const PrefService* const choices = Choices();
    const auto running = PageRecordingService::Get()->running();
    if (!choices || !running || running->owner != Owner::kPerson) return;
    PageRecordingService::Get()->Listen(choices->GetBoolean(kRecordPageSoundPref), MayHearMicrophone());
  }

  void ToggleMicrophone() {
    PrefService* const choices = Choices();
    if (!choices) return;
    if (MayHearMicrophone()) {
      choices->SetBoolean(kRecordMicrophonePref, false);
      return Listen();
    }
    if (system_permission_settings::CheckSystemAudioCapturePermission() == SystemPermission::kNotDetermined) {
      // macOS asks the person.
      return system_permission_settings::RequestSystemAudioCapturePermission(base::BindOnce(&RecordPage::MicrophoneAnswered, weak_.GetWeakPtr()));
    }
    MicrophoneAnswered();
  }

  void Dismiss() {
    if (!last_) return;
    last_.reset();
    last_ends_.Stop();
    Changed();
  }

  void ShowLast() {
    BrowserWindowInterface* const window = SomeWindow();
    if (last_ && window && !InATest()) platform_util::ShowItemInFolder(window->GetProfile(), last_->video.file);
  }

  // For the next ones and for the one that was just saved.
  void Use(const char* pref, std::string_view name) {
    PrefService* const choices = Choices();
    if (!choices) return;
    choices->SetString(pref, name);
    MakeLastAgain();
  }
  void UseBar(bool bar) {
    PrefService* const choices = Choices();
    if (!choices) return;
    choices->SetBoolean(kRecordBarPref, bar);
    MakeLastAgain();
  }

  // `for_next`: the one that was just saved stays as it is.
  void ChoosePicture(bool for_next) {
    BrowserWindowInterface* const window = SomeWindow();
    if (!window) return;
    if (picker_) {
      if (picked_over_) return;
      // The window it belonged to was closed with it, and it may never answer.
      picker_->ListenerDestroyed();
      picker_.reset();
    }
    picked_over_ = window->GetWeakPtr();
    picked_for_next_ = for_next;
    picker_ = ui::SelectFileDialog::Create(this, std::make_unique<ChromeSelectFilePolicy>(window->GetTabStripModel()->GetActiveWebContents()));
    if (!picker_) return;
    // While it is open the saved one stays.
    last_ends_.Stop();
    ui::SelectFileDialog::FileTypeInfo types;
    types.extensions = {{"jpg", "jpeg", "png", "heic", "heif", "tif", "tiff", "webp"}};
    picker_->SelectFile(ui::SelectFileDialog::SELECT_OPEN_FILE, u"Choose a Background", base::FilePath(), &types, 1, base::FilePath::StringType(), NativeOf(window));
  }
  // ui::SelectFileDialog::Listener:
  void FileSelected(const ui::SelectedFileInfo& file, int index) override {
    picker_.reset();
    PrefService* const choices = Choices();
    if (!choices) return;
    choices->SetFilePath(kRecordPicturePref, file.path());
    choices->SetString(kRecordBackgroundPref, "picture");
    if (!picked_for_next_) return MakeLastAgain();
    if (last_ && making_.empty()) LetGoLater();
  }
  void FileSelectionCanceled() override {
    picker_.reset();
    if (last_ && making_.empty()) LetGoLater();
  }

 private:
  struct Last {
    base::DictValue receipt;
    base::FilePath folder;
    SavedVideo video;
  };

  void MakeLastAgain() {
    if (!last_ || !making_.empty()) return;
    last_ends_.Stop();
    Make(last_->folder, last_->receipt.Clone());
  }

  void LetGoLater() { last_ends_.Start(FROM_HERE, kSavedShows, base::BindOnce(&RecordPage::Dismiss, base::Unretained(this))); }
  bool IsLast(const std::string& id) const { return last_ && *last_->receipt.FindString("id") == id; }

  static base::FilePath Folder(Profile* profile) {
    if (InATest()) return base::CommandLine::ForCurrentProcess()->GetSwitchValuePath(kCaptureDirSwitch);
    return DownloadPrefs::FromBrowserContext(profile)->DownloadPath();
  }

  void MicrophoneAnswered() {
    if (system_permission_settings::CheckSystemAudioCapturePermission() != SystemPermission::kAllowed) {
      return Say(u"Crescent may not use the microphone. Allow it in System Settings > Privacy & Security > Microphone.");
    }
    if (PrefService* const choices = Choices()) choices->SetBoolean(kRecordMicrophonePref, true);
    Listen();
  }

  // Of the person's recordings only.
  void Ended(base::FilePath folder, base::DictValue receipt) {
    const std::string* const state = receipt.FindString("state");
    if (state && *state == "cancelled") return;
    if (!receipt.FindBool("verified").value_or(false)) return Say(u"The recording cannot be used");
    Make(std::move(folder), std::move(receipt));
  }

  void Make(base::FilePath folder, base::DictValue receipt) {
    making_.push_back(*receipt.FindString("id"));
    Changed();
    PageRecordingService::Video video = VideoWanted(filmed_.get());
    // What was drawn can be something else: then the person is told.
    if (video.look.background == RecordingBackground::kDesktop || video.look.background == RecordingBackground::kPicture) receipt.Set("askedForPicture", true);
    else receipt.Remove("askedForPicture");
    PageRecordingService::Get()->MakeVideo(std::move(video), std::move(receipt), base::BindOnce(&RecordPage::Made, weak_.GetWeakPtr(), std::move(folder)));
  }

  void NotMaking(const std::string& id) {
    std::erase(making_, id);
    Changed();
  }

  void Made(base::FilePath folder, base::DictValue receipt) {
    const std::string id = *receipt.FindString("id");
    const base::DictValue* const finished = receipt.FindDict("finished");
    const std::string* const file = finished ? finished->FindString("file") : nullptr;
    if (!file) {
      NotMaking(id);
      if (IsLast(id)) {
        LetGoLater();
        return Say(u"The new video could not be made. The one you have is as it was.");
      }
      const std::string* const error = receipt.FindString("videoError");
      if (!error || *error != "disk_low") {
        // It is tried once more, after the next start.
        if (Service() && receipt.Find("leftOver")) Service()->Note(id, base::DictValue().Set("notMade", true));
        return Say(u"The video could not be made");
      }
      return Say(u"The video is not made yet: the disk is too full. Crescent tries again after its next start.");
    }
    Copy(std::move(folder), std::move(receipt));
  }

  void Copy(base::FilePath folder, base::DictValue receipt) {
    const base::DictValue* const finished = receipt.FindDict("finished");
    const std::string* const file = finished->FindString("file");
    const std::string* const reason = receipt.FindString("reason");
    const base::FilePath usual = InATest() ? folder : DownloadPrefs::GetDefaultDownloadDirectory();
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
        base::BindOnce(&CopyVideo, base::FilePath::FromUTF8Unsafe(*file), folder, usual, base::Time::FromMillisecondsSinceUnixEpoch(receipt.FindDouble("startedAtMs").value_or(0)),
                       IsLast(*receipt.FindString("id")) ? last_->video : SavedVideo()),
        base::BindOnce(&RecordPage::Saved, weak_.GetWeakPtr(), folder, reason ? *reason : std::string(), receipt.Clone()));
  }

  void Saved(base::FilePath folder, std::string reason, base::DictValue receipt, SavedVideo saved) {
    const std::string id = *receipt.FindString("id");
    const bool again = IsLast(id);
    // Its look may have been changed once more meanwhile, or another recording begun.
    const bool keep = !saved.file.empty() && !receipt.Find("leftOver") && !(Service() && Service()->running());
    const std::string* const drawn = receipt.FindStringByDottedPath("finished.background");
    const bool no_picture = drawn && *drawn == "dusk" && receipt.Find("askedForPicture");
    const base::FilePath video = saved.file;
    if (again && video.empty()) {
      NotMaking(id);
      LetGoLater();
      return Say(u"The new video could not be saved. The one you have is as it was.");
    }
    if (keep) {
      receipt.Remove("finished");
      last_.emplace(std::move(receipt), std::move(folder), std::move(saved));
      LetGoLater();
    } else if (again) {
      last_.reset();
    }
    NotMaking(id);
    if (again) return Say(no_picture ? u"That picture could not be read, so the video is on Dusk" : u"The video has its new look");
    if (video.empty()) return Say(u"The video could not be saved in your downloads folder. Crescent tries again after its next start.");
    if (Service()) Service()->Note(id, base::DictValue().Set("saved", true));
    Say(base::StrCat({WhyItEnded(reason), u"Recording saved to ", video.DirName().BaseName().LossyDisplayName(), no_picture ? u". The picture for its background could not be read, so it is on Dusk" : u""}));
    // Not for one the person did not just end: a window of another program would come over their work.
    if (reason != "requested" || InATest()) return;
    if (BrowserWindowInterface* const window = SomeWindow()) platform_util::ShowItemInFolder(window->GetProfile(), video);
  }

  static PageRecordingService* Service() { return PageRecordingService::Get(); }

  // The recordings of the person's from before this start whose video was not made or not saved.
  void LookForLeftOvers() {
    if (!PageRecordingService::Get()) return;
    if (!SomeWindow(/*also_private=*/false)) {
      left_over_.Start(FROM_HERE, kLeftOver, base::BindOnce(&RecordPage::LookForLeftOvers, base::Unretained(this)));
      return;
    }
    PageRecordingService::Get()->List(Owner::kPerson, base::BindOnce(&RecordPage::LeftOvers, weak_.GetWeakPtr()));
  }
  void LeftOvers(base::DictValue answer) {
    BrowserWindowInterface* const window = SomeWindow(/*also_private=*/false);
    base::ListValue* const all = answer.FindList("recordings");
    if (!window || !all) return;
    for (base::Value& each : *all) {
      base::DictValue* const receipt = each.GetDict().FindDict("receipt");
      const std::string* const by = receipt ? receipt->FindString("by") : nullptr;
      const std::string* const id = each.GetDict().FindString("id");
      if (!by || *by != "person" || !id || receipt->Find("saved") || receipt->Find("notMade") || !receipt->FindBool("verified").value_or(false)) continue;
      receipt->Set("id", *id);
      if (!receipt->FindDouble("startedAtMs")) {
        base::Time started;
        const std::string* const said = each.GetDict().FindString("startedAt");
        if (said && base::Time::FromUTCString(said->c_str(), &started)) receipt->Set("startedAtMs", started.InMillisecondsFSinceUnixEpoch());
      }
      // What was recorded since is on its way.
      if (base::Time::FromMillisecondsSinceUnixEpoch(receipt->FindDouble("startedAtMs").value_or(0)) >= began_) continue;
      receipt->Set("reason", "crescent_stopped");
      receipt->Set("leftOver", true);
      if (!receipt->FindStringByDottedPath("finished.file")) {
        Make(Folder(window->GetProfile()), std::move(*receipt));
        continue;
      }
      making_.push_back(*id);
      Changed();
      Copy(Folder(window->GetProfile()), std::move(*receipt));
    }
  }

  void Changed() {
    const bool shows = state().has_value();
    const bool moves = shows && !state()->saved;
    if (moves && !tick_.IsRunning()) tick_.Start(FROM_HERE, kTick, base::BindRepeating(&RecordPage::Changed, base::Unretained(this)));
    if (!moves) tick_.Stop();
    if (shows && !indicator_) indicator_ = RecordPageIndicator::Create();
    if (indicator_) indicator_->Refresh();
    Listeners().Notify();
  }

  const base::Time began_ = base::Time::Now();
  std::vector<std::string> making_;  // whose videos are made or copied, in that order
  std::optional<Last> last_;         // the one saved last, while it is shown
  base::OneShotTimer last_ends_;
  scoped_refptr<ui::SelectFileDialog> picker_;
  base::WeakPtr<BrowserWindowInterface> picked_over_;
  bool picked_for_next_ = false;
  base::WeakPtr<BrowserWindowInterface> filmed_;  // the last one
  std::unique_ptr<RecordPageIndicator> indicator_;
  base::RepeatingTimer tick_;
  base::OneShotTimer left_over_;
  base::CallbackListSubscription changed_;
  base::WeakPtrFactory<RecordPage> weak_{this};
};

std::unique_ptr<RecordPage>& Current() {
  static base::NoDestructor<std::unique_ptr<RecordPage>> current;
  return *current;
}

class RecordMenu : public ui::SimpleMenuModel, public ui::SimpleMenuModel::Delegate {
 public:
  explicit RecordMenu(const RecordPageState& state) : SimpleMenuModel(this), backgrounds_(this), frame_(this) {
    if (state.making) {
      AddItem(kMaking, u"Making the video\u2026");
      return;
    }
    if (state.saved) {
      AddItem(kShow, u"Show in Finder");
      AddLooks();
      AddSeparator(ui::NORMAL_SEPARATOR);
      AddItem(kDone, u"Done");
      return;
    }
    AddItem(kStop, u"Stop Recording");
    // A script's own film is not the person's to change; they can end it.
    if (state.by_script) return;
    AddItem(kPause, state.paused ? u"Resume Recording" : u"Pause Recording");
    AddItem(kDelete, u"Delete Recording");
    AddSeparator(ui::NORMAL_SEPARATOR);
    AddCheckItem(kPageSound, u"Record the Page\u2019s Sound");
    AddCheckItem(kMicrophone, u"Record the Microphone");
    AddLooks();
    paused_ = state.paused;
  }

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int id) const override {
    // Without a background there is no window on it.
    if (id == kFrame || id == kBar || IsMargin(id)) return Choices() && Choices()->GetString(kRecordBackgroundPref) != "none";
    return id != kMaking;
  }
  bool IsCommandIdChecked(int id) const override {
    const PrefService* const choices = Choices();
    if (!choices) return false;
    if (id == kPageSound) return choices->GetBoolean(kRecordPageSoundPref);
    if (id == kMicrophone) return RecordPage::MayHearMicrophone();
    if (id == kBar) return choices->GetBoolean(kRecordBarPref);
    if (IsMargin(id)) return choices->GetString(kRecordMarginPref) == MarginOf(id).name;
    return id >= kFirstBackground && choices->GetString(kRecordBackgroundPref) == BackgroundOf(id).name;
  }
  void ExecuteCommand(int id, int event_flags) override {
    PageRecordingService* const service = PageRecordingService::Get();
    PrefService* const choices = Choices();
    if (!service || !Current() || !choices) return;
    // The menu may have stood open while the recording ended and a script began one.
    const auto running = service->running();
    const bool own = running && running->owner == Owner::kPerson;
    if (id == kStop) return StopRecordingPage();
    if (id == kPause && own) {
      paused_ ? service->Resume(Owner::kPerson) : service->Pause(Owner::kPerson);
    } else if (id == kDelete && own) {
      service->Cancel(Owner::kPerson, base::DoNothing());
    } else if (id == kPageSound) {
      choices->SetBoolean(kRecordPageSoundPref, !choices->GetBoolean(kRecordPageSoundPref));
      Current()->Listen();
    } else if (id == kMicrophone) {
      Current()->ToggleMicrophone();
    } else if (id == kShow) {
      Current()->ShowLast();
    } else if (id == kDone) {
      Current()->Dismiss();
    } else if (id == kChoosePicture) {
      Current()->ChoosePicture(/*for_next=*/false);
    } else if (id == kBar) {
      Current()->UseBar(!choices->GetBoolean(kRecordBarPref));
    } else if (IsMargin(id)) {
      Current()->Use(kRecordMarginPref, MarginOf(id).name);
    } else if (id >= kFirstBackground) {
      Current()->Use(kRecordBackgroundPref, BackgroundOf(id).name);
    }
  }

 private:
  void AddLooks() {
    const PrefService* const choices = Choices();
    const base::FilePath own = choices ? choices->GetFilePath(kRecordPicturePref) : base::FilePath();
    for (size_t i = 0; i < kBackgrounds.size(); ++i) {
      if (i == kFirstPicture) backgrounds_.AddSeparator(ui::NORMAL_SEPARATOR);
      const int id = kFirstBackground + static_cast<int>(i);
      if (std::string_view(kBackgrounds[i].name) != "picture") {
        backgrounds_.AddCheckItem(id, kBackgrounds[i].title);
      } else if (!own.empty()) {
        backgrounds_.AddCheckItem(id, ui::EscapeMenuLabelAmpersands(own.BaseName().LossyDisplayName()));
      }
    }
    backgrounds_.AddItem(kChoosePicture, u"Choose Picture\u2026");
    AddSubMenu(kBackground, u"Background", &backgrounds_);
    for (size_t i = 0; i < kMargins.size(); ++i) frame_.AddCheckItem(kFirstMargin + static_cast<int>(i), kMargins[i].title);
    frame_.AddSeparator(ui::NORMAL_SEPARATOR);
    frame_.AddCheckItem(kBar, u"Title Bar");
    AddSubMenu(kFrame, u"Frame", &frame_);
  }

  static const Named& BackgroundOf(int id) { return kBackgrounds[static_cast<size_t>(id - kFirstBackground)]; }

  static bool IsMargin(int id) { return id >= kFirstMargin && id < kFirstMargin + static_cast<int>(kMargins.size()); }
  static const Named& MarginOf(int id) { return kMargins[static_cast<size_t>(id - kFirstMargin)]; }

  ui::SimpleMenuModel backgrounds_;
  ui::SimpleMenuModel frame_;
  bool paused_ = false;
};

}  // namespace

bool CanRecordPage(BrowserWindowInterface* browser) {
  const PageRecordingService* const service = PageRecordingService::Get();
  if (!service || !Current() || !browser) return false;
  if (const auto running = service->running()) return !running->ending;
  const TabStripModel* const model = browser->GetTabStripModel();
  return browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL && !browser->GetProfile()->IsOffTheRecord() && model && model->GetActiveWebContents() &&
         !IsCaptureBlocked(model->GetActiveWebContents());
}

void ToggleRecordPage(BrowserWindowInterface* browser) {
  if (!CanRecordPage(browser)) return;
  PageRecordingService::Get()->running() ? StopRecordingPage() : Current()->SetUp(browser);
}

std::u16string RecordPageCommandName() {
  const PageRecordingService* const service = PageRecordingService::Get();
  return service && service->running() ? u"Stop Recording" : u"Record Page";
}

std::optional<RecordPageState> GetRecordPageState() { return Current() ? Current()->state() : std::nullopt; }

base::CallbackListSubscription AddRecordPageChanged(base::RepeatingClosure changed) { return Listeners().Add(std::move(changed)); }

std::unique_ptr<ui::SimpleMenuModel> CreateRecordPageMenu() {
  const std::optional<RecordPageState> state = GetRecordPageState();
  return state ? std::make_unique<RecordMenu>(*state) : nullptr;
}

void StopRecordingPage() {
  if (Current()) Current()->Stop();
}

void DismissSavedRecording() {
  if (Current()) Current()->Dismiss();
}

void StartRecordPageForBrowser() {
  if (!Current() && PageRecordingService::Get()) Current() = std::make_unique<RecordPage>();
}

void StopRecordPageForBrowser() {
  CloseRecordSetupCard();
  Current().reset();
}

#else

bool CanRecordPage(BrowserWindowInterface* browser) { return false; }
void ToggleRecordPage(BrowserWindowInterface* browser) {}
std::u16string RecordPageCommandName() { return u"Record Page"; }
std::optional<RecordPageState> GetRecordPageState() { return std::nullopt; }
base::CallbackListSubscription AddRecordPageChanged(base::RepeatingClosure changed) { return base::CallbackListSubscription(); }
std::unique_ptr<ui::SimpleMenuModel> CreateRecordPageMenu() { return nullptr; }
void StopRecordingPage() {}
void DismissSavedRecording() {}
void StartRecordPageForBrowser() {}
void StopRecordPageForBrowser() {}

#endif

}  // namespace crescent
