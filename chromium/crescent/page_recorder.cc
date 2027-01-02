// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recorder.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/barrier_closure.h"
#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/time_formatting.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/token.h"
#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "components/viz/host/client_frame_sink_video_capturer.h"
#include "components/viz/host/host_frame_sink_manager.h"
#include "content/public/browser/crescent_film_hooks.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/devtools_agent_host_client_channel.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/page_capture.h"
#include "crescent/page_recorder_input.h"
#include "crescent/page_recording_film.h"
#include "crescent/page_recording_policy.h"
#include "crescent/page_recording_sound.h"
#include "crescent/page_recording_store.h"
#include "crescent/peek.h"
#include "media/capture/mojom/video_capture_buffer.mojom.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/input/web_keyboard_event.h"
#include "third_party/blink/public/common/input/web_mouse_event.h"
#include "third_party/blink/public/common/input/web_mouse_wheel_event.h"
#include "third_party/blink/public/common/web_preferences/web_preferences.h"
#include "third_party/inspector_protocol/crdtp/dispatch.h"
#include "third_party/inspector_protocol/crdtp/json.h"
#include "third_party/inspector_protocol/crdtp/protocol_core.h"
#include "ui/compositor/compositor.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/gpu_memory_buffer_handle.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

// A tool's screenshot of a whole page, or of a part, makes the page another size for about this long.
constexpr base::TimeDelta kScreenshotLasts = base::Milliseconds(1500);
constexpr int kPicturesASecond = 30;
// What a crash may lose of the list; the film loses more.
constexpr base::TimeDelta kListWritten = base::Milliseconds(250);
constexpr base::TimeDelta kLookAround = base::Milliseconds(50);
constexpr base::TimeDelta kLookAtDisk = base::Seconds(5);
constexpr base::TimeDelta kTidy = base::Hours(24);
constexpr char kSoundFile[] = "sound.m4a";
// A page that has not answered by then is asked again whether it has drawn.
constexpr base::TimeDelta kAskAgain = base::Seconds(1);
// At most one line for plain keys in this time: one for each would give away how long a password is, and the rhythm it is typed in.
constexpr base::TimeDelta kKeysApart = base::Seconds(1);
// The cursor is drawn no oftener than the film has pictures. A fast mouse says much more, and would fill the list.
constexpr base::TimeDelta kMovesApart = base::Milliseconds(15);

// The hooks in content are for one recording.
bool g_recording = false;

base::DictValue Problem(std::string_view error) {
  return base::DictValue().Set("error", error);
}

// Hears when a filmed page opens another, moves to another process, or goes.
class PageWatch : public content::WebContentsObserver {
 public:
  class Owner {
   public:
    virtual void PageOpened(content::WebContents* opened) = 0;
    virtual void PageMoved() = 0;
    virtual void PageGone() = 0;

   protected:
    virtual ~Owner() = default;
  };
  PageWatch(Owner* owner, content::WebContents* page) : content::WebContentsObserver(page), owner_(owner) {}

  void RenderFrameHostChanged(content::RenderFrameHost* old_host, content::RenderFrameHost* new_host) override {
    if (new_host->IsInPrimaryMainFrame()) owner_->PageMoved();
  }
  void DidOpenRequestedURL(content::WebContents* new_contents, content::RenderFrameHost* source, const GURL& url, const content::Referrer& referrer,
                           WindowOpenDisposition disposition, ui::PageTransition transition, bool started_from_context_menu, bool renderer_initiated) override {
    if (disposition == WindowOpenDisposition::kNewForegroundTab || disposition == WindowOpenDisposition::kNewPopup || disposition == WindowOpenDisposition::kNewWindow)
      owner_->PageOpened(new_contents);  // deletes this
  }
  void WebContentsDestroyed() override { owner_->PageGone(); }

 private:
  raw_ptr<Owner> owner_;
};

// A page that was open before its private fields were covered. It may look as it did then until it has drawn again. Going back to a page kept as it was left, or on to one made ready beforehand,
// brings another such page.
class OpenedBefore : public content::WebContentsObserver {
 public:
  explicit OpenedBefore(content::WebContents* page) : content::WebContentsObserver(page) {}

  content::WebContents* page() const { return web_contents(); }
  bool waits() const { return waits_; }

  void DidFinishNavigation(content::NavigationHandle* moved) override {
    if (!moved->HasCommitted() || !moved->IsInPrimaryMainFrame() || !(moved->IsServedFromBackForwardCache() || moved->IsPrerenderedPageActivation())) return;
    WaitAgain();
  }
  void WaitAgain() {
    waits_ = true;
    ++turn;
    asked = drawn = base::TimeTicks();
    hidden.clear();
  }
  void Clear() { waits_ = false; }
  // A frame that was not shown could not draw then, and is shown now.
  bool HiddenIsShown() const {
    return std::ranges::any_of(hidden, [](const content::GlobalRenderFrameHostId& id) {
      content::RenderFrameHost* const frame = content::RenderFrameHost::FromID(id);
      return frame && frame->IsRenderFrameLive() && frame->GetView() && frame->GetView()->IsShowing();
    });
  }

  int turn = 0;  // an answer from before the last move says nothing
  base::TimeTicks asked;
  base::TimeTicks drawn;
  std::vector<content::GlobalRenderFrameHostId> hidden;

 private:
  bool waits_ = true;
};

}  // namespace

class PageRecorder::Impl : public viz::mojom::FrameSinkVideoConsumer, public PageWatch::Owner {
 public:
  explicit Impl(base::FilePath folder) : store_(new PageRecordingStore(std::move(folder)), base::OnTaskRunnerDeleter(files_)) {
    // A browser may run for weeks. What is a week old goes also when nobody records.
    tidy_.Start(FROM_HERE, kTidy, base::BindRepeating(&Impl::List, base::Unretained(this), std::string(), base::BindRepeating([](base::DictValue) {})));
  }
  ~Impl() override {
    if (finish_) finish_->stop.store(true, std::memory_order_relaxed);
    if (state_ == RecordingState::kIdle) return;
    // Nothing may be held again by what goes on now. The film is not closed: the next start finds it.
    state_ = RecordingState::kFinishing;
    WriteList();
    Unhook();
    g_recording = false;
  }

  // --- What is asked ---

  void Start(RecordingOptions options, Reply reply) {
    if (state_ != RecordingState::kIdle) return std::move(reply).Run(Problem("already_recording").Set("id", id_));
    if (g_recording) return std::move(reply).Run(Problem("already_recording"));
    content::WebContents* first = options.page.get();
    BrowserWindowInterface* window = options.window.get();
    if (first) {
      BrowserWindowInterface* const has_it = WindowOf(first);
      if (window && window != has_it) return std::move(reply).Run(Problem("no_window"));
      window = has_it;
    } else if (!window) {
      ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* one) {
        if (one->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL || one->GetProfile()->IsOffTheRecord()) return true;
        window = one;
        return false;
      });
    }
    if (window && !first) first = window->GetTabStripModel()->GetActiveWebContents();
    if (!window || !first) return std::move(reply).Run(Problem("no_window"));
    if (std::ranges::any_of(options.follow_tool ? std::vector<content::WebContents*>{first} : PagesShownIn(window), &IsCaptureBlocked)) return std::move(reply).Run(Problem("capture_blocked"));

    g_recording = true;
    options_ = options;
    Become(RecordingState::kStarting);
    ++take_number_;
    follows_tool_ = options.follow_tool;
    cover_ = options.cover_private_fields;
    longest_ = RecordingLongestFor(options.longest);
    window_ = window->GetWeakPtr();
    context_ = first->GetBrowserContext()->UniqueId();
    id_ = base::StrCat({"r", base::ToLowerASCII(base::HexEncode(base::RandBytesAsVector(8)))});
    started_reply_ = std::move(reply);
    Forget();
    page_watch_ = std::make_unique<PageWatch>(this, first);
    asked_at_ = base::Time::Now();
    files_->PostTaskAndReplyWithResult(FROM_HERE,
                                       base::BindOnce(
                                           [](PageRecordingStore* store, std::string id, base::Time now, std::string by, std::string finishing) {
                                             store->Recover(now, base::BindRepeating(&LookAtRecordingFilm), {}, finishing);
                                             std::pair<base::FilePath, const char*> made(base::FilePath(), nullptr);
                                             const int64_t free = store->FreeBytes();
                                             if (free >= 0 && free < kRecordingDiskToStart) {
                                               made.second = "disk_low";
                                               return made;
                                             }
                                             made.first = store->Make(id, now, by);
                                             if (made.first.empty()) made.second = "cannot_write";
                                             return made;
                                           },
                                           store_.get(), id_, asked_at_, options_.by, finish_ ? finish_->id : std::string()),
                                       base::BindOnce(&Impl::Made, weak_.GetWeakPtr(), take_number_));
  }

  base::DictValue Pause() {
    if (state_ == RecordingState::kRecording) {
      Become(RecordingState::kPaused);
      clock_.Pause(base::TimeTicks::Now());
      if (sound_) sound_->Pause(base::TimeTicks::Now());
      capturer_->Stop();
      Note("pause");
      awake_.clear();
      LetGo();
    }
    return state_ == RecordingState::kPaused ? Status() : Problem("no_recording");
  }

  base::DictValue Resume() {
    if (state_ == RecordingState::kPaused) {
      clock_.Resume(base::TimeTicks::Now());
      if (sound_) sound_->Resume(base::TimeTicks::Now());
      Become(RecordingState::kRecording);
      Note("resume");
      KeepDrawing();
      Capture();
    }
    return state_ == RecordingState::kRecording ? Status() : Problem("no_recording");
  }

  void Listen(bool pages, bool microphone) {
    if (!sound_ || state_ == RecordingState::kIdle || state_ == RecordingState::kFinishing) return;
    sound_->Listen(pages, microphone);
    if (state_ != RecordingState::kPaused) KeepDrawing();
  }

  base::DictValue Mark(const std::string& name) {
    if (state_ != RecordingState::kRecording && state_ != RecordingState::kPaused) return Problem("no_recording");
    if (marks_.size() >= kRecordingMarks) return Problem("too_many_marks");
    std::string cut;
    base::TruncateUTF8ToByteSize(name, kRecordingMarkName, &cut);
    marks_.Append(base::DictValue().Set("atMs", FilmMs()).Set("name", cut));
    Note("mark", base::DictValue().Set("name", cut));
    return Status();
  }

  void Stop(Reply reply) {
    restarts_ = false;
    if (state_ == RecordingState::kIdle) return std::move(reply).Run(last_receipt_ ? last_receipt_->Clone() : Problem("no_recording"));
    stopped_replies_.push_back(std::move(reply));
    if (state_ == RecordingState::kStarting) {
      start_cancelled_ = true;
      return GiveUp("cancelled");
    }
    End(RecordingEnd::kRequested);
  }

  void Cancel(Reply reply) {
    if (state_ == RecordingState::kIdle) return std::move(reply).Run(Problem("no_recording"));
    throw_away_ = true;
    Stop(std::move(reply));
  }

  base::DictValue Status() const {
    base::DictValue status;
    status.Set("state", RecordingStateName(state_));
    if (finish_) status.Set("finishing", base::DictValue().Set("part", finish_->part.load(std::memory_order_relaxed)));
    if (state_ == RecordingState::kIdle) return status;
    const base::TimeTicks now = base::TimeTicks::Now();
    status.Set("id", id_);
    status.Set("follows", follows_tool_ ? "tool" : "window");
    status.Set("durationMs", clock_.At(now).InMillisecondsF());
    status.Set("pausedMs", clock_.Paused(now).InMillisecondsF());
    status.Set("longestMs", longest_.InMillisecondsF());
    status.Set("width", size_.width());
    status.Set("height", size_.height());
    status.Set("frames", Frames());
    status.Set("actions", actions_);
    status.Set("marks", static_cast<int>(marks_.size()));
    status.Set("waits", Waits());
    return status;
  }

  void NoteOf(const std::string& id, base::DictValue more) {
    files_->PostTask(FROM_HERE, base::BindOnce(base::IgnoreResult(&PageRecordingStore::Note), base::Unretained(store_.get()), id, std::move(more)));
  }
  std::string finishing() const { return finish_ ? finish_->id : std::string(); }

  void List(const std::string& by, Reply reply) {
    files_->PostTaskAndReplyWithResult(FROM_HERE,
                                       base::BindOnce(
                                           [](PageRecordingStore* store, std::string running, std::string finishing, std::string owner) {
                                             store->Recover(base::Time::Now(), base::BindRepeating(&LookAtRecordingFilm), running, finishing);
                                             base::ListValue all;
                                             for (StoredRecording& one : store->List()) {
                                               if (!one.Of(owner)) continue;
                                               all.Append(base::DictValue()
                                                              .Set("id", one.id)
                                                              .Set("state", one.state)
                                                              .Set("startedAt", base::TimeFormatAsIso8601(one.started))
                                                              .Set("receipt", std::move(one.receipt)));
                                             }
                                             return base::DictValue().Set("recordings", std::move(all));
                                           },
                                           store_.get(), Running(), finish_ ? finish_->id : std::string(), by),
                                       std::move(reply));
  }

  void Finish(const std::string& by, const std::string& id, RecordingEditOptions edit, RecordingLook look, Reply reply) {
    if (finish_) return std::move(reply).Run(Problem("already_finishing").Set("id", finish_->id));
    finish_ = base::MakeRefCounted<Finishing>();
    finish_->id = id;
    files_->PostTaskAndReplyWithResult(FROM_HERE,
                                       base::BindOnce(
                                           [](PageRecordingStore* store, std::string wanted, std::string owner) {
                                             std::pair<std::string, base::FilePath> found;
                                             std::optional<StoredRecording> one;
                                             if (!wanted.empty()) one = store->Find(wanted, owner);
                                             // The newest that plays.
                                             for (StoredRecording& each : wanted.empty() ? store->List() : std::vector<StoredRecording>()) {
                                               if (each.state == "recording" || !each.Of(owner) || !each.receipt.FindBool("verified").value_or(false)) continue;
                                               one = std::move(each);
                                               break;
                                             }
                                             if (one && one->state != "recording" && one->receipt.FindBool("verified").value_or(false)) found = {one->id, one->folder};
                                             if (const int64_t free = store->FreeBytes(); free >= 0 && free < kRecordingDiskToGoOn) found.second = base::FilePath();
                                             return found;
                                           },
                                           store_.get(), id, by),
                                       base::BindOnce(&Impl::FinishFound, weak_.GetWeakPtr(), edit, std::move(look), std::move(reply)));
  }

  base::DictValue CancelFinish() {
    if (!finish_) return Problem("no_recording");
    finish_->stop.store(true, std::memory_order_relaxed);
    return base::DictValue().Set("state", "cancelling");
  }

  void Restart(Reply reply) {
    if (state_ != RecordingState::kRecording && state_ != RecordingState::kPaused) return std::move(reply).Run(Problem("no_recording"));
    RecordingOptions again = options_;
    again.window = window_;
    again.page = follows_tool_ && page() ? page()->GetWeakPtr() : base::WeakPtr<content::WebContents>();
    // All takes together are no longer than the first may have been: that is what was asked for, and allowed.
    again.longest = std::max(longest_ - clock_.At(base::TimeTicks::Now()), base::Seconds(1));
    Stop(base::BindOnce(
        [](base::WeakPtr<Impl> self, RecordingOptions options, Reply after, base::DictValue receipt) {
          if (!self) return;
          // Stopped once more meanwhile: that one meant it.
          if (!self->restarts_) return std::move(after).Run(Problem("cancelled").Set("stopped", std::move(receipt)));
          // Start() would look for a window by itself. Here it may only be the one that was filmed.
          if (!options.window || (options.follow_tool && !options.page)) return std::move(after).Run(Problem("no_window").Set("stopped", std::move(receipt)));
          self->Start(std::move(options), base::BindOnce([](Reply last, base::DictValue first, base::DictValue started) { std::move(last).Run(std::move(started).Set("stopped", std::move(first))); },
                                                         std::move(after), std::move(receipt)));
        },
        weak_.GetWeakPtr(), std::move(again), std::move(reply)));
    restarts_ = true;
  }

  void SetChanged(base::RepeatingClosure changed) { changed_ = std::move(changed); }

  std::string by() const {
    if (state_ != RecordingState::kIdle) return options_.by;
    const std::string* const last = last_receipt_ ? last_receipt_->FindString("by") : nullptr;
    return last ? *last : std::string();
  }

  // --- The filmed page ---

  // A filmed page opened this one in front: the film goes there.
  void PageOpened(content::WebContents* opened) override {
    if (!follows_tool_ || !opened) return;
    // If it is a Peek, the film has been to it: showing its tab again later must not pull the film back.
    peek_seen_ = opened;
    Follow(opened, "opened");
  }
  void PageMoved() override {
    if (follows_tool_) Aim();
  }
  void PageGone() override { gone_ = true; }

 private:
  // Shared with the thread that makes the video.
  struct Finishing : base::RefCountedThreadSafe<Finishing> {
    std::string id;
    std::atomic<bool> stop = false;
    std::atomic<double> part = 0;

   private:
    friend class base::RefCountedThreadSafe<Finishing>;
    ~Finishing() = default;
  };

  void FinishFound(RecordingEditOptions edit, RecordingLook look, Reply reply, std::pair<std::string, base::FilePath> found) {
    if (found.second.empty()) {
      finish_.reset();
      Tell();
      return std::move(reply).Run(Problem(found.first.empty() ? "no_recording" : "disk_low"));
    }
    finish_->id = found.first;
    if (finish_->stop.load(std::memory_order_relaxed)) {
      finish_.reset();
      Tell();
      return std::move(reply).Run(Problem("cancelled").Set("id", found.first));
    }
    RecordingFinishRequest request{found.second.AppendASCII("film.mp4"), found.second.AppendASCII("events.jsonl"), found.second.Append(kSoundFile), found.second.AppendASCII("finished.mp4"), edit, std::move(look)};
    // Quitting does not wait for it; the film and the list are still there.
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
        base::BindOnce(
            [](RecordingFinishRequest what, scoped_refptr<Finishing> shared) {
              return FinishRecording(what, base::BindRepeating(
                                               [](scoped_refptr<Finishing> how, double part) {
                                                 how->part.store(part, std::memory_order_relaxed);
                                                 return !how->stop.load(std::memory_order_relaxed);
                                               },
                                               shared));
            },
            request, finish_),
        base::BindOnce(&Impl::FinishMade, weak_.GetWeakPtr(), request.to, base::TimeTicks::Now(), std::move(reply)));
  }

  void FinishMade(base::FilePath path, base::TimeTicks asked, Reply reply, RecordingFinished made) {
    const std::string id = std::exchange(finish_, nullptr)->id;
    Tell();
    if (made.problem == "cancelled") return std::move(reply).Run(Problem("cancelled").Set("id", id));
    if (made.problem == "disk_low") return std::move(reply).Run(Problem("disk_low").Set("id", id));
    if (!made.problem.empty()) return std::move(reply).Run(Problem("finish_failed").Set("id", id).Set("problem", made.problem));
    base::DictValue finished;
    finished.Set("file", path.AsUTF8Unsafe());
    finished.Set("durationMs", made.length.InMillisecondsF());
    finished.Set("bytes", static_cast<double>(made.bytes));
    finished.Set("width", made.size.width());
    finished.Set("height", made.size.height());
    finished.Set("background", RecordingBackgroundName(made.background));
    finished.Set("zooms", made.zooms);
    finished.Set("presses", made.presses);
    finished.Set("captions", made.captions);
    finished.Set("sound", made.sound);
    finished.Set("tookMs", (base::TimeTicks::Now() - asked).InMillisecondsF());
    if (const std::string* last = last_receipt_ ? last_receipt_->FindString("id") : nullptr; last && *last == id) last_receipt_->Set("finished", finished.Clone());
    files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&PageRecordingStore::NoteFinished, base::Unretained(store_.get()), id, finished.Clone()),
                                       base::BindOnce(
                                           [](Reply then, base::DictValue answer, bool noted) {
                                             // Deleted while it was made: then the video is gone too.
                                             std::move(then).Run(noted ? std::move(answer) : Problem("no_recording"));
                                           },
                                           std::move(reply), base::DictValue().Set("id", id).Set("state", "finished").Set("finished", std::move(finished))));
  }

  void Become(RecordingState state) {
    state_ = state;
    Tell();
  }
  void Tell() {
    if (changed_) base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, changed_);
  }

  content::WebContents* page() const { return page_watch_ ? page_watch_->web_contents() : nullptr; }

  void Forget() {
    clock_ = RecordingClock();
    size_ = source_size_ = gfx::Size();
    part_ = gfx::Rect();
    film_rect_ = gfx::RectF();
    part_since_ = base::TimeTicks();
    aimed_ = viz::FrameSinkId();
    last_surface_ = 0;
    freeze_until_ = freeze_all_until_ = last_plain_key_ = last_move_ = last_wheel_ = base::TimeTicks();
    blocked_ = RecordingBlockedPages();
    resting_.reset();
    look_again_ = false;
    before_.clear();
    waited_.clear();
    not_before_ = base::TimeTicks();
    pictures_ = dropped_ = frozen_ = uncovered_pictures_ = actions_ = held_ = gave_up_ = 0;
    held_longest_ = held_total_ = base::TimeDelta();
    marks_ = base::ListValue();
    pages_ = base::ListValue();
    list_.clear();
    shown_ = peek_seen_ = nullptr;
    gone_ = throw_away_ = last_was_key_ = false;
    problem_.clear();
    last_receipt_.reset();
  }

  // --- Start ---

  void Made(int take, std::pair<base::FilePath, const char*> made) {
    if (take != take_number_ || state_ != RecordingState::kStarting) {
      // Given up meanwhile.
      if (!made.first.empty()) files_->PostTask(FROM_HERE, base::BindOnce([](PageRecordingStore* store, std::string id) { store->Remove(id); }, store_.get(), made.first.BaseName().MaybeAsASCII()));
      return;
    }
    if (made.second) return GiveUp(made.second);
    folder_ = made.first;
    if (!page() || !window_) return GiveUp("no_window");
    auto& hooks = content::GetCrescentFilmHooks();
    hooks.cover_private_fields = cover_;
    hooks.on_input = base::BindRepeating(&Impl::OnInput, base::Unretained(this));
    hooks.on_accessibility_action = base::BindRepeating(&Impl::OnAccessibility, base::Unretained(this));
    hooks.on_tool_command = base::BindRepeating(&Impl::OnToolCommand, base::Unretained(this));
    // No page that is open now is in a picture before it has drawn without what its private fields hold, whenever it comes into the film.
    for (content::WebContents* open : content::UpdateWebPreferencesForFilm()) {
      if (cover_) before_.push_back(std::make_unique<OpenedBefore>(open));
    }
    if (options_.sound) {
      sound_ = std::make_unique<RecordingSound>(folder_.Append(kSoundFile));
      sound_->Listen(options_.pages_sound, options_.microphone);
    }
    KeepDrawing();
    first_picture_.Start(FROM_HERE, kRecordingFirstPicture, base::BindOnce(&Impl::NoPicture, base::Unretained(this)));
    OpenFilm(take);
  }

  void OpenFilm(int take) {
    if (!page() || !page()->GetRenderWidgetHostView() || !Area() || !Area()->GetWidget()) return GiveUp("no_window");
    const gfx::Size view = follows_tool_ ? page()->GetRenderWidgetHostView()->GetViewBounds().size() : Area()->size();
    size_ = gfx::ScaleToRoundedSize(view, page()->GetRenderWidgetHostView()->GetDeviceScaleFactor());
    capture_size_ = size_ = gfx::Size(size_.width() / 2 * 2, size_.height() / 2 * 2);
    if (!follows_tool_) size_ = RecordingPartInPicture(PartNow(), view, gfx::Rect(capture_size_)).size();
    if (size_.IsEmpty()) return GiveUp("no_picture");
    files_->PostTaskAndReplyWithResult(FROM_HERE,
                                       base::BindOnce(
                                           [](base::FilePath path, gfx::Size size) {
                                             std::string problem;
                                             std::unique_ptr<RecordingFilm> film = RecordingFilm::Open(path, size, problem);
                                             return std::make_pair(std::move(film), problem);
                                           },
                                           folder_.AppendASCII("film.mp4"), size_),
                                       base::BindOnce(&Impl::Begin, weak_.GetWeakPtr(), take));
  }

  void Begin(int take, std::pair<std::unique_ptr<RecordingFilm>, std::string> opened) {
    if (take != take_number_ || state_ != RecordingState::kStarting) return;
    problem_ = opened.second;
    if (!opened.first) return GiveUp("encoder_failed");
    if (!Area() || !Area()->GetWidget()) return GiveUp("no_window");
    film_ = std::move(opened.first);
    if (!follows_tool_) {
      // The pages, splits and Peeks of the window are one branch of its layers, so a tab switch is just the next picture.
      views::View* area = Area();
      if (!area->layer()) {
        area->SetPaintToLayer();
        area->layer()->SetFillsBoundsOpaquely(false);
        made_layer_ = true;
      }
      area_id_ = viz::SubtreeCaptureId(base::Token::CreateRandom());
      area->layer()->SetSubtreeCaptureId(area_id_);
    }
    capturer_ = Area()->GetWidget()->GetCompositor()->context_factory()->GetHostFrameSinkManager()->CreateVideoCapturer();
    capturer_->SetFormat(media::PIXEL_FORMAT_NV12);
    capturer_->SetMinCapturePeriod(base::Hertz(kPicturesASecond));
    capturer_->SetMinSizeChangePeriod(base::TimeDelta());
    capturer_->SetAutoThrottlingEnabled(false);
    capturer_->SetAnimationFpsLockIn(false, 1.f);
    capturer_->SetResolutionConstraints(capture_size_, capture_size_, /*use_fixed_aspect_ratio=*/true);
    Aim();
    Capture();
    look_around_.Start(FROM_HERE, kLookAround, base::BindRepeating(&Impl::LookAround, base::Unretained(this)));
    look_at_disk_.Start(FROM_HERE, kLookAtDisk, base::BindRepeating(&Impl::LookAtDisk, base::Unretained(this)));
  }

  void Capture() {
    capturer_->Start(this, viz::mojom::BufferFormatPreference::kPreferMappableSharedImage);
    capturer_->RequestRefreshFrame();
  }

  void Began() {
    first_picture_.Stop();
    Become(RecordingState::kRecording);
    Note("start");
    NotePage(follows_tool_ ? "first" : "shown");
    if (started_reply_) std::move(started_reply_).Run(Status().Set("startedAt", base::TimeFormatAsIso8601(started_at_)).Set("codec", "h264").Set("fps", kPicturesASecond));
  }

  // --- End ---

  void Unhook() {
    first_picture_.Stop();
    look_around_.Stop();
    look_at_disk_.Stop();
    write_list_.Stop();
    if (capturer_) {
      capturer_->StopAndResetConsumer();
      // Not now: this may be inside one of its own calls.
      base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, std::move(capturer_));
    }
    if (views::View* area = Area(); area && area->layer() && area_id_.is_valid()) {
      area->layer()->SetSubtreeCaptureId(viz::SubtreeCaptureId());
      if (made_layer_) area->DestroyLayer();
    }
    made_layer_ = false;
    area_id_ = viz::SubtreeCaptureId();
    auto& hooks = content::GetCrescentFilmHooks();
    hooks.cover_private_fields = false;
    hooks.on_input.Reset();
    hooks.on_accessibility_action.Reset();
    hooks.on_tool_command.Reset();
    content::UpdateWebPreferencesForFilm();
    awake_.clear();
    before_.clear();
    page_watch_.reset();
    LetGo();
  }

  void NoPicture() { GiveUp(std::ranges::any_of(PagesInFilm(), &IsCaptureBlocked) ? "capture_blocked" : "no_picture"); }

  // The start did not come to a first picture: nothing is kept.
  void GiveUp(const char* error) {
    Unhook();
    base::DictValue answer = Problem(error);
    if (!problem_.empty()) answer.Set("problem", problem_);
    auto gone = base::BindOnce(&Impl::GaveUp, weak_.GetWeakPtr(), std::move(answer));
    if (film_) {
      // The writer is closed before its file goes.
      film_->Close(base::TimeDelta(), base::BindOnce([](base::OnceClosure then, bool) { std::move(then).Run(); }, RemoveFolder(std::move(gone))));
    } else {
      RemoveFolder(std::move(gone)).Run();
    }
    sound_.reset();  // it has written nothing yet
    Become(RecordingState::kFinishing);
  }

  base::OnceClosure RemoveFolder(base::OnceClosure then) {
    return base::BindOnce(
        [](scoped_refptr<base::SequencedTaskRunner> files, PageRecordingStore* store, std::string id, base::OnceClosure after) {
          files->PostTaskAndReply(FROM_HERE, base::BindOnce([](PageRecordingStore* s, std::string i) { s->Remove(i); }, store, id), std::move(after));
        },
        files_, store_.get(), folder_.empty() ? std::string() : id_, std::move(then));
  }

  void GaveUp(base::DictValue answer) {
    film_.reset();
    folder_.clear();
    Become(RecordingState::kIdle);
    g_recording = false;
    const std::string id = id_;
    auto stopped = std::exchange(stopped_replies_, {});
    if (started_reply_) std::move(started_reply_).Run(std::move(answer));
    const bool cancelled = std::exchange(start_cancelled_, false);
    for (Reply& reply : stopped) std::move(reply).Run(cancelled ? base::DictValue().Set("state", "cancelled").Set("id", id) : Problem("no_recording"));
  }

  void End(RecordingEnd why) {
    if (state_ != RecordingState::kRecording && state_ != RecordingState::kPaused) return;
    const base::TimeTicks now = base::TimeTicks::Now();
    const base::TimeDelta end = clock_.At(now);
    Note("stop", base::DictValue().Set("why", RecordingEndName(why)));
    Become(RecordingState::kFinishing);
    base::DictValue receipt;
    receipt.Set("id", id_);
    receipt.Set("by", options_.by);
    receipt.Set("reason", RecordingEndName(why));
    receipt.Set("film", folder_.AppendASCII("film.mp4").AsUTF8Unsafe());
    receipt.Set("startedAt", base::TimeFormatAsIso8601(started_at_));
    receipt.Set("startedAtMs", started_at_.InMillisecondsFSinceUnixEpoch());
    receipt.Set("wallMs", (end + clock_.Paused(now)).InMillisecondsF());
    receipt.Set("pausedMs", clock_.Paused(now).InMillisecondsF());
    receipt.Set("codec", "h264");
    receipt.Set("fps", kPicturesASecond);
    receipt.Set("follows", follows_tool_ ? "tool" : "window");
    receipt.Set("frames", Frames());
    receipt.Set("pages", pages_.Clone());
    receipt.Set("marks", marks_.Clone());
    receipt.Set("actions", actions_);
    receipt.Set("waits", Waits());
    receipt.Set("coversPrivateFields", cover_);
    Unhook();
    WriteList();
    if (!sound_) return CloseFilm(end, std::move(receipt), false);
    sound_->End(now, base::BindOnce(&Impl::CloseFilm, weak_.GetWeakPtr(), end, std::move(receipt)));
  }

  void CloseFilm(base::TimeDelta end, base::DictValue receipt, bool heard) {
    sound_.reset();
    receipt.Set("sound", heard);
    film_->Close(end, base::BindOnce(&Impl::Closed, weak_.GetWeakPtr(), std::move(receipt)));
  }

  void Closed(base::DictValue receipt, bool good) {
    if (!good && !film_->problem().empty()) receipt.Set("problem", film_->problem());
    film_.reset();
    if (throw_away_) return Verified(std::move(receipt), std::nullopt);
    // Reading a long film takes a while. Quitting does not wait for it: the next start looks at the film then.
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
                                                 base::BindOnce(&ReadRecordingFilm, folder_.AppendASCII("film.mp4")), base::BindOnce(&Impl::Verified, weak_.GetWeakPtr(), std::move(receipt)));
  }

  void Verified(base::DictValue receipt, std::optional<RecordingFilmFacts> facts) {
    receipt.Set("verified", facts.has_value());
    receipt.Set("state", facts ? "done" : "failed");
    if (facts) {
      receipt.Set("durationMs", facts->length.InMillisecondsF());
      receipt.Set("bytes", static_cast<double>(facts->bytes));
      receipt.Set("width", facts->size.width());
      receipt.Set("height", facts->size.height());
    }
    files_->PostTaskAndReplyWithResult(FROM_HERE,
                                       base::BindOnce(
                                           [](PageRecordingStore* store, std::string id, base::Time started, bool throw_away, base::DictValue done) {
                                             if (throw_away) {
                                               store->Remove(id);
                                               return base::DictValue().Set("id", id).Set("state", "cancelled");
                                             }
                                             if (!store->Finish(id, started, base::Time::Now(), done.Clone())) done.Set("problem", "the receipt could not be written");
                                             return done;
                                           },
                                           store_.get(), id_, asked_at_, throw_away_, std::move(receipt)),
                                       base::BindOnce(&Impl::Finished, weak_.GetWeakPtr()));
  }

  void Finished(base::DictValue receipt) {
    const std::string* state = receipt.FindString("state");
    if (throw_away_ && state && *state != "cancelled") {
      // Cancelled while the file was being looked at.
      files_->PostTask(FROM_HERE, base::BindOnce([](PageRecordingStore* store, std::string id) { store->Remove(id); }, store_.get(), id_));
      receipt = base::DictValue().Set("id", id_).Set("state", "cancelled");
    }
    Become(RecordingState::kIdle);
    g_recording = false;
    folder_.clear();
    last_receipt_ = receipt.Clone();
    const auto ended = std::exchange(options_.ended, {});
    for (Reply& reply : std::exchange(stopped_replies_, {})) std::move(reply).Run(receipt.Clone());
    if (ended) ended.Run(std::move(receipt));
  }

  // --- What is filmed ---

  views::View* Area() const {
    BrowserWindowInterface* window = window_.get();
    BrowserView* view = window ? BrowserView::GetBrowserViewForBrowser(window) : nullptr;
    return view ? view->multi_contents_view() : nullptr;
  }

  // Of Area().
  gfx::Rect PartNow() const {
    if (!Area()) return gfx::Rect();
    gfx::Rect part = FilmedPartOf(window_.get());
    if (!part.IsEmpty()) part.Offset(-Area()->GetBoundsInScreen().OffsetFromOrigin());
    return part;
  }

  void Aim() {
    if (!capturer_) return;
    viz::VideoCaptureTarget target;
    if (follows_tool_) {
      if (!page() || !page()->GetPrimaryMainFrame()->GetRenderWidgetHost()) return;
      target = viz::VideoCaptureTarget(page()->GetPrimaryMainFrame()->GetRenderWidgetHost()->GetFrameSinkId());
    } else {
      if (!Area() || !Area()->GetWidget()) return;
      target = viz::VideoCaptureTarget(Area()->GetWidget()->GetCompositor()->frame_sink_id(), area_id_);
    }
    if (target.frame_sink_id == aimed_) return;
    aimed_ = target.frame_sink_id;
    capturer_->ChangeTarget(target);
  }

  static bool Has(BrowserWindowInterface* window, content::WebContents* wanted) {
    TabStripModel* const model = window->GetTabStripModel();
    for (int i = 0; i < model->count(); ++i) {
      tabs::TabInterface* const tab = model->GetTabAtIndex(i);
      if (tab->GetContents() == wanted || PeekPageOf(tab) == wanted) return true;
    }
    return false;
  }

  // The window a page is in, as a tab or as a Peek.
  static BrowserWindowInterface* WindowOf(content::WebContents* wanted) {
    BrowserWindowInterface* found = nullptr;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* one) {
      if (Has(one, wanted)) found = one;
      return !found;
    });
    return found;
  }

  // The pages a picture can show now.
  std::vector<content::WebContents*> PagesInFilm() const {
    if (!follows_tool_) return PagesShownIn(window_.get());
    return page() ? std::vector<content::WebContents*>{page()} : std::vector<content::WebContents*>();
  }
  // Keeps the pages in the film drawing, in front or not, and lets go of those that have left it.
  void KeepDrawing() {
    const std::vector<content::WebContents*> pages = PagesInFilm();
    std::erase_if(awake_, [&](const auto& kept) { return !kept.first || !std::ranges::contains(pages, kept.first.get()); });
    for (content::WebContents* one : pages) {
      if (std::ranges::contains(awake_, one, [](const auto& kept) { return kept.first.get(); })) continue;
      awake_.emplace_back(one->GetWeakPtr(), one->IncrementCapturerCount(gfx::Size(), /*stay_hidden=*/false, /*stay_awake=*/true, /*is_activity=*/false));
    }
    if (!sound_) return;
    // What the person does not hear is not in it, and what may not be pictured is not heard either.
    std::vector<content::WebContents*> heard = pages;
    std::erase_if(heard, [](content::WebContents* one) { return one->IsAudioMuted() || IsCaptureBlocked(one); });
    sound_->SetPages(heard);
  }

  // True while a page in the film may still look as it did before the cover. A page that was hidden then draws only once it is shown, and until it has, its old picture is on the screen.
  bool WaitsForCover(base::TimeTicks taken) {
    std::erase_if(before_, [](const auto& one) { return !one->page(); });
    const std::vector<content::WebContents*> pages = PagesInFilm();
    // A page that left the film while it still waited may be in a picture that is under way.
    if (std::ranges::any_of(waited_, [&](const content::WebContents* one) { return !std::ranges::contains(pages, one); })) not_before_ = base::TimeTicks::Now() + kRecordingCoverToScreen;
    waited_.clear();
    bool waits = taken < not_before_;
    for (content::WebContents* one : pages) {
      auto found = std::ranges::find(before_, one, [](const auto& entry) { return entry->page(); });
      if (found == before_.end()) continue;
      OpenedBefore& old = **found;
      if (old.HiddenIsShown()) old.WaitAgain();
      if (!old.waits()) continue;
      if (!old.drawn.is_null() && taken >= old.drawn + kRecordingCoverToScreen) {
        old.Clear();
        continue;
      }
      waits = true;
      waited_.push_back(one);
      if (!old.drawn.is_null() || (!old.asked.is_null() && base::TimeTicks::Now() - old.asked < kAskAgain)) continue;
      old.asked = base::TimeTicks::Now();
      old.hidden.clear();
      DrawingFrames(one, &old.hidden);
      AfterTold(one, base::BindOnce(
                         [](base::WeakPtr<Impl> self, base::WeakPtr<content::WebContents> page, int turn) {
                           if (!self || !page) return;
                           auto it = std::ranges::find(self->before_, page.get(), [](const auto& entry) { return entry->page(); });
                           if (it != self->before_.end() && (*it)->turn == turn) (*it)->drawn = base::TimeTicks::Now();
                         },
                         weak_.GetWeakPtr(), one->GetWeakPtr(), old.turn));
    }
    return waits;
  }

  void LookForBlocked() { blocked_.See(std::ranges::any_of(PagesInFilm(), &IsCaptureBlocked), base::TimeTicks::Now()); }

  void Follow(content::WebContents* page_now, const char* why) {
    // Never from one Profile into another, nor into a private window.
    if (page_now == page() || page_now->GetBrowserContext()->UniqueId() != context_) return;
    if (page_now->GetPrimaryMainFrame()->GetRenderWidgetHost() == nullptr) return;
    WaitsForCover(base::TimeTicks::Now());  // what leaves now is in pictures that are under way
    LookForBlocked();
    page_watch_ = std::make_unique<PageWatch>(this, page_now);
    gone_ = false;
    if (BrowserWindowInterface* const there = WindowOf(page_now)) window_ = there->GetWeakPtr();
    if (state_ != RecordingState::kPaused) KeepDrawing();
    Aim();
    NotePage(why);
    if (capturer_ && state_ == RecordingState::kRecording) capturer_->RequestRefreshFrame();
  }

  void LookAround() {
    const base::TimeTicks now = base::TimeTicks::Now();
    LookForBlocked();
    // A still page sends no other picture by itself after one that was held back.
    if (look_again_ && !blocked_.MayShow(now) && capturer_ && state_ != RecordingState::kPaused && !WaitsForCover(now) && now > freeze_all_until_) {
      look_again_ = false;
      capturer_->RequestRefreshFrame();
    }
    if (state_ == RecordingState::kStarting) return;
    // A page a tool opened in a window of its own may outlive the window the film began in.
    if (follows_tool_ && page() && (!window_ || !Has(window_.get(), page()))) {
      if (BrowserWindowInterface* const there = WindowOf(page())) window_ = there->GetWeakPtr();
    }
    if (!window_) return End(RecordingEnd::kWindowClosed);
    if (clock_.At(now) >= longest_) return End(RecordingEnd::kLongest);
    if (clock_.ThisPause(now) >= kRecordingLongestPause) return End(RecordingEnd::kPausedTooLong);
    if (state_ == RecordingState::kRecording) KeepDrawing();
    tabs::TabInterface* active = window_->GetTabStripModel()->GetActiveTab();
    content::WebContents* peek = active ? PeekPageOf(active) : nullptr;
    content::WebContents* shown = peek ? peek : active ? active->GetContents() : nullptr;
    if (!follows_tool_) {
      if (shown && shown != shown_) {
        const bool first = !shown_;
        shown_ = shown;
        if (!first) NotePage(peek ? "peek" : "shown");
      }
      return;
    }
    // A Peek over the filmed page is where the work goes on; when it closes, the page under it is.
    for (int i = 0; page() && i < window_->GetTabStripModel()->count(); ++i) {
      tabs::TabInterface* tab = window_->GetTabStripModel()->GetTabAtIndex(i);
      if (tab->GetContents() != page()) continue;
      content::WebContents* over = PeekPageOf(tab);
      if (over && over != peek_seen_) {
        peek_seen_ = over;
        Follow(over, "peek");
      }
      break;
    }
    if (gone_ && shown) {
      gone_ = false;
      Follow(shown, "the filmed page closed");
    }
  }

  void LookAtDisk() {
    files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&PageRecordingStore::FreeBytes, base::Unretained(store_.get())),
                                       base::BindOnce(
                                           [](base::WeakPtr<Impl> self, int take, int64_t free) {
                                             if (self && take == self->take_number_ && free >= 0 && free < kRecordingDiskToGoOn) self->End(RecordingEnd::kDiskLow);
                                           },
                                           weak_.GetWeakPtr(), take_number_));
  }

  // --- Pictures ---

  void OnFrameCaptured(media::mojom::VideoBufferHandlePtr data, media::mojom::VideoFrameInfoPtr info, const gfx::Rect& content_rect,
                       mojo::PendingRemote<viz::mojom::FrameSinkVideoConsumerFrameCallbacks> callbacks) override {
    if (state_ != RecordingState::kRecording && state_ != RecordingState::kStarting) return;
    const base::TimeTicks taken = info->metadata.capture_begin_time.value_or(base::TimeTicks::Now());
    const gfx::Size source = info->metadata.capture.source_size.value_or(gfx::Size());
    if (base::TimeTicks::Now() < freeze_until_ && source != source_size_) {
      ++frozen_;
      return;
    }
    if (base::TimeTicks::Now() < freeze_all_until_) {
      ++frozen_;
      look_again_ = true;
      return;
    }
    // A page that no picture may be taken of: the film stands still while it shows, and goes on with the first picture that was taken after it.
    LookForBlocked();
    if (blocked_.MayShow(taken)) {
      ++frozen_;
      look_again_ = true;
      return;
    }
    if (WaitsForCover(taken)) {
      ++uncovered_pictures_;
      look_again_ = true;
      return;
    }
    if (!data->is_gpu_memory_buffer_handle()) {
      problem_ = "the pictures are not in surfaces";
      return Broken();
    }
    gfx::Rect part;
    if (follows_tool_) {
      film_rect_ = gfx::RectF(content_rect);
    } else {
      const gfx::Rect now = PartNow();
      if (now != part_) {
        if (!part_.IsEmpty()) part_since_ = base::TimeTicks::Now();
        part_ = now;
      }
      if (now.IsEmpty() || base::TimeTicks::Now() - part_since_ < kRecordingSettles) {
        ++frozen_;
        look_again_ = true;
        return;
      }
      part = RecordingPartInPicture(now, Area()->size(), content_rect);
      film_rect_ = RecordingFitIn(part.size(), size_);
    }
    source_size_ = source;
    const gfx::GpuMemoryBufferHandle picture = std::move(data->get_gpu_memory_buffer_handle());
    // Asked for a picture when nothing new has reached the screen yet, the capturer sends its last one again, in the same surface.
    const uint32_t surface = RecordingPictureSurface(picture);
    const bool again = surface && surface == last_surface_;
    last_surface_ = surface;
    auto keep = std::make_unique<mojo::PendingRemote<viz::mojom::FrameSinkVideoConsumerFrameCallbacks>>(std::move(callbacks));
    const RecordingFilm::Added added = film_->Add(picture, part, clock_.At(taken), base::DoNothingWithBoundArgs(std::move(keep)));
    if (added == RecordingFilm::Added::kFailed) {
      problem_ = film_->problem();
      return Broken();
    }
    added == RecordingFilm::Added::kYes ? ++pictures_ : ++dropped_;
    if (state_ == RecordingState::kStarting) {
      if (added != RecordingFilm::Added::kYes) return capturer_->RequestRefreshFrame();
      clock_.Start(taken);
      if (sound_) sound_->Begin(taken);
      started_at_ = base::Time::Now() - (base::TimeTicks::Now() - taken);
      Began();  // may end the recording
      if (state_ != RecordingState::kRecording) return;
    }
    // A picture the encoder had no room for is not in the film: nothing goes on for it.
    if (added != RecordingFilm::Added::kYes) {
      look_again_ = true;  // it may have been the last one of a page that is still now
      if (!waits_.empty()) capturer_->RequestRefreshFrame();
      return;
    }
    // One at a time: what goes on may make another wait, or end the film.
    while (true) {
      auto due = std::ranges::find_if(waits_, [&](const Wait& wait) { return RecordingPictureShows(taken, wait.drawn, again); });
      if (due == waits_.end()) return;
      base::OnceClosure go = std::move(due->go);
      waits_.erase(due);
      std::move(go).Run();
    }
  }

  // The encoder is gone. What it has written so far may still play.
  void Broken() {
    if (state_ == RecordingState::kStarting) return GiveUp("encoder_failed");
    End(RecordingEnd::kEncoderFailed);
  }

  void OnNewCaptureVersion(const media::CaptureVersion&) override {}
  void OnFrameWithEmptyRegionCapture() override {}
  void OnStopped() override {}
  void OnLog(const std::string& message) override {}

  // --- Waiting for the page ---

  // The frames of `page` that each draw for themselves: the main one, and those from other sites. One that the page does not show never draws, nor does what is in it; those go to `hidden`.
  static std::vector<content::RenderFrameHost*> DrawingFrames(content::WebContents* page, std::vector<content::GlobalRenderFrameHostId>* hidden = nullptr) {
    std::vector<content::RenderFrameHost*> frames;
    page->GetPrimaryMainFrame()->ForEachRenderFrameHostWithAction([&](content::RenderFrameHost* frame) {
      using Next = content::RenderFrameHost::FrameIterationAction;
      if (!frame->IsRenderFrameLive() || (frame->GetParent() && frame->GetParent()->GetRenderWidgetHost() == frame->GetRenderWidgetHost())) return Next::kContinue;
      if (frame->GetParent() && (!frame->GetView() || !frame->GetView()->IsShowing())) {
        if (hidden) hidden->push_back(frame->GetGlobalId());
        return Next::kSkipChildren;
      }
      frames.push_back(frame);
      return Next::kContinue;
    });
    return frames;
  }

  // Runs `go` once every frame of `page` has drawn with the preferences it was sent last. Being told to draw takes another way to the page than they do, and may overtake them; a question to
  // the frame does not.
  void AfterTold(content::WebContents* page, base::OnceClosure go) {
    const std::vector<content::RenderFrameHost*> frames = DrawingFrames(page);
    base::RepeatingClosure each = base::BarrierClosure(
        frames.size(), base::BindOnce(
                           [](base::WeakPtr<Impl> self, base::WeakPtr<content::WebContents> told, base::OnceClosure then) {
                             if (self && told) self->AfterDrawn(told.get(), std::move(then));
                           },
                           weak_.GetWeakPtr(), page->GetWeakPtr(), std::move(go)));
    for (content::RenderFrameHost* frame : frames) frame->GetCanonicalUrl(base::BindOnce([](base::RepeatingClosure each, const std::optional<GURL>&) { each.Run(); }, each));
  }

  // Runs `go` once every frame of `page` has drawn what it has now. That may be never.
  void AfterDrawn(content::WebContents* page, base::OnceClosure go) {
    const std::vector<content::RenderFrameHost*> frames = DrawingFrames(page);
    base::RepeatingClosure each = base::BarrierClosure(frames.size(), std::move(go));
    for (content::RenderFrameHost* frame : frames)
      frame->InsertVisualStateCallback(base::BindOnce([](base::RepeatingClosure each, bool) { each.Run(); }, each));
  }

  struct Wait {
    int number;
    base::TimeTicks drawn;  // null until the page has drawn; then a picture from after it is enough
    base::OnceClosure go;
  };

  // Runs `go` once the film has a picture of `page_now` as it is now, and no later than the longest hold after it `came`: what stood in a line behind another has waited already.
  void HoldForPicture(content::WebContents* page_now, base::TimeTicks came, base::OnceClosure go) {
    if (state_ != RecordingState::kRecording || !page_now) return std::move(go).Run();
    const base::TimeDelta left = came + kRecordingLongestHold - base::TimeTicks::Now();
    const int number = ++wait_number_;
    waits_.push_back({number, base::TimeTicks(),
                      base::BindOnce(
                          [](Impl* self, base::TimeTicks asked, base::OnceClosure after) {
                            const base::TimeDelta took = base::TimeTicks::Now() - asked;
                            ++self->held_;
                            self->held_total_ += took;
                            self->held_longest_ = std::max(self->held_longest_, took);
                            std::move(after).Run();
                          },
                          base::Unretained(this), came, std::move(go))});
    AfterDrawn(page_now, base::BindOnce(&Impl::Drawn, weak_.GetWeakPtr(), number));
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&Impl::GiveUpWaiting, weak_.GetWeakPtr(), number), std::max(left, base::TimeDelta()));
  }

  std::vector<Wait>::iterator WaitOf(int number) {
    return std::ranges::find(waits_, number, &Wait::number);
  }

  void Drawn(int number) {
    auto wait = WaitOf(number);
    if (wait == waits_.end()) return;
    wait->drawn = base::TimeTicks::Now();
    // Not at once: that would use up the next picture's turn on the old one.
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE,
                                                                    base::BindOnce(
                                                                        [](base::WeakPtr<Impl> self, int waiting) {
                                                                          if (self && self->capturer_ && self->WaitOf(waiting) != self->waits_.end()) self->capturer_->RequestRefreshFrame();
                                                                        },
                                                                        weak_.GetWeakPtr(), number),
                                                                    kRecordingToScreen);
  }

  void GiveUpWaiting(int number) {
    auto wait = WaitOf(number);
    if (wait == waits_.end()) return;
    ++gave_up_;
    base::OnceClosure go = std::move(wait->go);
    waits_.erase(wait);
    std::move(go).Run();
  }

  // Whatever still waits goes on now.
  void LetGo() {
    for (Wait& wait : std::exchange(waits_, {})) std::move(wait.go).Run();
  }

  // --- What tools do ---

  struct Command {
    base::WeakPtr<content::WebContents> page;
    bool hold;
    base::TimeTicks came;
    base::OnceClosure go;
  };

  void OnToolCommand(content::DevToolsAgentHostClientChannel* channel, base::span<const uint8_t> message, base::OnceClosure go) {
    Command command{nullptr, false, base::TimeTicks::Now(), std::move(go)};
    const std::string_view bytes = base::as_string_view(message);
    const bool input = bytes.find("Input.") != std::string_view::npos;
    const bool shot = bytes.find("Page.captureScreenshot") != std::string_view::npos;
    const bool marks = bytes.find("Overlay.highlight") != std::string_view::npos || bytes.find("DOM.highlight") != std::string_view::npos;
    if (input || shot || marks || bytes.find("Page.navigate") != std::string_view::npos) {
      std::string json;
      crdtp::json::ConvertCBORToJSON(crdtp::SpanFrom(message), &json);
      const std::optional<base::DictValue> read = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
      const std::string* method = read ? read->FindString("method") : nullptr;
      const std::string* type = read ? read->FindStringByDottedPath("params.type") : nullptr;
      if (method) {
        content::WebContents* page_of_tool = channel->GetAgentHost()->GetWebContents();
        const bool acts = method->starts_with("Input.") || *method == "Page.navigate";
        if (acts && follows_tool_ && page_of_tool) Follow(page_of_tool, "a tool works here");
        if (*method == "Page.captureScreenshot" && InFilm(page_of_tool)) {
          freeze_until_ = base::TimeTicks::Now() + kScreenshotLasts;
          // In a film of the window the pictures keep their size when the page in it changes for a moment.
          if (!follows_tool_ && (read->FindDictByDottedPath("params.clip") || read->FindBoolByDottedPath("params.captureBeyondViewport").value_or(false))) freeze_all_until_ = freeze_until_;
        }
        if ((method->starts_with("Overlay.highlight") || method->starts_with("DOM.highlight")) && state_ == RecordingState::kRecording && InFilm(page_of_tool)) {
          // A tool's marks on the page stay out of the film: answered, not drawn.
          channel->DispatchProtocolMessageToClient(crdtp::CreateResponse(read->FindInt("id").value_or(0), nullptr)->Serialize());
          return;
        }
        // The first key after something else, and every press.
        const bool key = *method == "Input.dispatchKeyEvent" || *method == "Input.insertText";
        const bool press = (*method == "Input.dispatchMouseEvent" && type && *type == "mousePressed") ||
                           (*method == "Input.dispatchTouchEvent" && type && *type == "touchStart") || *method == "Input.synthesizeTapGesture" ||
                           (key && !last_was_key_);
        if (method->starts_with("Input.")) last_was_key_ = key;
        if (press && InFilm(page_of_tool)) {
          command.hold = true;
          command.page = page_of_tool->GetWeakPtr();
        }
      }
    }
    // One line for each session: nothing sent after a held press may pass it.
    std::deque<Command>& line = lines_[channel];
    line.push_back(std::move(command));
    if (line.size() == 1) RunLine(channel);
  }

  void RunLine(content::DevToolsAgentHostClientChannel* channel) {
    auto it = lines_.find(channel);
    while (it != lines_.end() && !it->second.empty()) {
      Command& next = it->second.front();
      if (next.hold) {
        next.hold = false;
        HoldForPicture(next.page.get(), next.came, base::BindOnce(&Impl::RunLine, base::Unretained(this), channel));
        return;
      }
      base::OnceClosure go = std::move(next.go);
      // Taken off after it has run: what it sends meanwhile joins the line.
      std::move(go).Run();
      it = lines_.find(channel);
      if (it != lines_.end()) it->second.pop_front();
    }
    if (it != lines_.end()) lines_.erase(it);
  }

  struct Accessible {
    base::WeakPtr<content::WebContents> page;
    gfx::Rect box;
    std::string_view kind;
    bool hold;
    base::TimeTicks came;
    base::OnceClosure go;
  };

  // `kind` is "press", "focus" or "value", or empty for anything else, which is only kept in its place behind what waits.
  void OnAccessibility(content::WebContents* page_of_tool, const gfx::Rect& box, std::string_view kind, base::OnceClosure go) {
    if (follows_tool_ && page_of_tool && kind == "press") Follow(page_of_tool, "a tool works here");
    const bool hold = !kind.empty() && InFilm(page_of_tool);
    accessible_.push_back({page_of_tool ? page_of_tool->GetWeakPtr() : nullptr, box, kind, hold, base::TimeTicks::Now(), std::move(go)});
    if (accessible_.size() == 1) RunAccessible();
  }

  void RunAccessible() {
    while (!accessible_.empty()) {
      Accessible& next = accessible_.front();
      if (next.hold) {
        next.hold = false;
        HoldForPicture(next.page.get(), next.came, base::BindOnce(&Impl::NoteAndRunAccessible, base::Unretained(this)));
        return;
      }
      base::OnceClosure go = std::move(next.go);
      std::move(go).Run();
      accessible_.pop_front();
    }
  }

  void NoteAndRunAccessible() {
    const Accessible& next = accessible_.front();
    if (next.page && state_ == RecordingState::kRecording) {
      base::DictValue note;
      Place(note, next.page.get(), gfx::PointF(next.box.CenterPoint()));
      const gfx::RectF at = InPicture(next.page.get(), gfx::RectF(next.box));
      note.Set("r", base::ListValue().Append(at.x()).Append(at.y()).Append(at.width()).Append(at.height()));
      note.Set("via", "accessibility");
      ++actions_;
      Note(next.kind, std::move(note));
    }
    RunAccessible();
  }

  // --- The list of what was done ---

  bool InFilm(content::WebContents* page_now) const { return page_now && std::ranges::contains(PagesInFilm(), page_now); }

  // A box in a page's view, in the film's pixels.
  gfx::RectF InPicture(content::WebContents* page_now, gfx::RectF box) {
    gfx::Size view;
    // No view: its process is gone.
    if (!page_now->GetRenderWidgetHostView()) return box;
    if (follows_tool_) {
      view = page_now->GetRenderWidgetHostView()->GetViewBounds().size();
    } else if (Area()) {
      const gfx::Rect area = Area()->GetBoundsInScreen();
      const gfx::Rect bounds = page_now->GetRenderWidgetHostView()->GetViewBounds();
      box.Offset(bounds.x() - area.x() - part_.x(), bounds.y() - area.y() - part_.y());
      view = part_.size();
    }
    if (view.IsEmpty()) return box;
    const float x = film_rect_.width() / view.width(), y = film_rect_.height() / view.height();
    return gfx::RectF(film_rect_.x() + box.x() * x, film_rect_.y() + box.y() * y, box.width() * x, box.height() * y);
  }

  void Place(base::DictValue& note, content::WebContents* page_now, gfx::PointF at) {
    const gfx::RectF spot = InPicture(page_now, gfx::RectF(at, gfx::SizeF()));
    note.Set("x", spot.x());
    note.Set("y", spot.y());
  }

  void OnInput(content::RenderWidgetHost* widget, const blink::WebInputEvent& event) {
    using Type = blink::WebInputEvent::Type;
    const Type type = event.GetType();
    const char* kind = nullptr;
    switch (type) {
      case Type::kMouseDown:
      case Type::kTouchStart: kind = "down"; break;
      case Type::kMouseUp:
      case Type::kTouchEnd: kind = "up"; break;
      case Type::kMouseMove: kind = "move"; break;
      case Type::kMouseWheel: kind = "wheel"; break;
      case Type::kRawKeyDown:
      case Type::kKeyDown: kind = "key"; break;
      default: return;
    }
    if (state_ != RecordingState::kRecording) return;
    content::WebContents* from = content::GetWebContentsOfWidget(widget);
    if (!InFilm(from) || !widget->GetView()) return;
    base::DictValue note;
    if (blink::WebInputEvent::IsMouseEventType(type) || type == Type::kMouseWheel) {
      const auto& mouse = static_cast<const blink::WebMouseEvent&>(event);
      Place(note, from, widget->GetView()->TransformPointToRootCoordSpaceF(mouse.PositionInWidget()));
      if (type == Type::kMouseDown) note.Set("clicks", mouse.ClickCount());
    } else if (type == Type::kRawKeyDown || type == Type::kKeyDown) {
      // Only that something is being typed: what, and how much, is nobody's business.
      const int code = static_cast<const blink::WebKeyboardEvent&>(event).windows_key_code;
      if (code == 13) note.Set("name", "Enter");
      if (code == 9) note.Set("name", "Tab");
      if (code == 27) note.Set("name", "Escape");
      if (!note.contains("name")) {
        const base::TimeTicks now = base::TimeTicks::Now();
        if (now - last_plain_key_ < kKeysApart) return;
        last_plain_key_ = now;
      }
    }
    if (event.GetModifiers() & blink::WebInputEvent::kFromDebugger) {
      note.Set("via", "debugging protocol");
    } else if (const int sender = SenderOfSystemEvent()) {
      note.Set("via", base::StrCat({"process ", base::NumberToString(sender)}));
    } else {
      note.Set("via", "person");
    }
    if (type == Type::kMouseDown || type == Type::kTouchStart) ++actions_;
    if (type == Type::kMouseMove) {
      const base::TimeTicks now = base::TimeTicks::Now();
      if (now - last_move_ < kMovesApart) {
        // Where the cursor comes to rest is said all the same: the last one is written before what comes next.
        Stamp(kind, note);
        resting_ = std::move(note);
        return;
      }
      last_move_ = now;
      resting_.reset();
    } else if (type == Type::kMouseWheel) {
      const base::TimeTicks now = base::TimeTicks::Now();
      if (now - last_wheel_ < kMovesApart) return;
      last_wheel_ = now;
    }
    Note(kind, std::move(note));
  }

  double FilmMs() const { return clock_.At(base::TimeTicks::Now()).InMillisecondsF(); }

  void Stamp(std::string_view kind, base::DictValue& note) const {
    note.Set("t", FilmMs() / 1000);
    note.Set("k", kind);
    note.Set("wall", base::Time::Now().InMillisecondsFSinceUnixEpoch());
  }
  void WriteResting() {
    if (const std::optional<base::DictValue> note = std::exchange(resting_, std::nullopt)) base::StrAppend(&list_, {base::WriteJson(*note).value_or("{}"), "\n"});
  }

  void Note(std::string_view kind, base::DictValue note = base::DictValue()) {
    WriteResting();
    Stamp(kind, note);
    base::StrAppend(&list_, {base::WriteJson(note).value_or("{}"), "\n"});
    if (!write_list_.IsRunning()) write_list_.Start(FROM_HERE, kListWritten, base::BindOnce(&Impl::WriteList, base::Unretained(this)));
  }

  void NotePage(std::string_view why) {
    if (state_ != RecordingState::kRecording && state_ != RecordingState::kPaused) return;
    pages_.Append(base::DictValue().Set("atMs", FilmMs()).Set("why", why));
    Note("page", base::DictValue().Set("why", why));
  }

  void WriteList() {
    WriteResting();
    if (list_.empty()) return;
    files_->PostTask(FROM_HERE, base::BindOnce([](PageRecordingStore* store, std::string id, std::string lines) { store->AddEvents(id, lines); }, store_.get(), id_, std::exchange(list_, {})));
  }

  base::DictValue Frames() const {
    return base::DictValue().Set("written", pictures_).Set("dropped", dropped_).Set("heldBackForScreenshots", frozen_).Set("heldBackForCover", uncovered_pictures_);
  }

  std::string Running() const { return state_ == RecordingState::kIdle ? std::string() : id_; }
  base::DictValue Waits() const {
    return base::DictValue().Set("count", held_).Set("totalMs", held_total_.InMillisecondsF()).Set("longestMs", held_longest_.InMillisecondsF()).Set("gaveUp", gave_up_);
  }

  // Everything on the disk happens here, in order.
  const scoped_refptr<base::SequencedTaskRunner> files_ =
      base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN});
  const std::unique_ptr<PageRecordingStore, base::OnTaskRunnerDeleter> store_;

  RecordingState state_ = RecordingState::kIdle;
  base::RepeatingClosure changed_;
  bool restarts_ = false;  // another starts once this one has ended
  RecordingOptions options_;  // as it was started
  int take_number_ = 0;
  std::string id_;
  base::FilePath folder_;
  bool follows_tool_ = false;
  bool cover_ = true;
  bool throw_away_ = false;
  bool start_cancelled_ = false;
  base::TimeDelta longest_;
  Reply started_reply_;
  std::vector<Reply> stopped_replies_;
  std::optional<base::DictValue> last_receipt_;
  std::string problem_;
  scoped_refptr<Finishing> finish_;

  base::WeakPtr<BrowserWindowInterface> window_;
  std::string context_;
  std::unique_ptr<PageWatch> page_watch_;
  bool gone_ = false;
  bool made_layer_ = false;
  viz::SubtreeCaptureId area_id_;
  viz::FrameSinkId aimed_;
  std::vector<std::unique_ptr<OpenedBefore>> before_;
  std::vector<raw_ptr<content::WebContents, DisableDanglingPtrDetection>> waited_;  // compared only
  base::TimeTicks not_before_;
  raw_ptr<content::WebContents, DisableDanglingPtrDetection> shown_ = nullptr;      // compared only
  raw_ptr<content::WebContents, DisableDanglingPtrDetection> peek_seen_ = nullptr;  // compared only
  std::vector<std::pair<base::WeakPtr<content::WebContents>, base::ScopedClosureRunner>> awake_;

  std::unique_ptr<viz::ClientFrameSinkVideoCapturer> capturer_;
  std::unique_ptr<RecordingFilm> film_;
  std::unique_ptr<RecordingSound> sound_;
  RecordingClock clock_;
  base::Time asked_at_;
  base::Time started_at_;
  gfx::Size size_;
  gfx::Size source_size_;
  gfx::Size capture_size_;  // of the pictures the film is cut from
  gfx::Rect part_;          // of Area(), where its pages are; for a film that follows a tool empty
  base::TimeTicks part_since_;
  gfx::RectF film_rect_;    // where in the film the page or that part is
  base::TimeTicks freeze_until_;      // pictures of another size
  base::TimeTicks freeze_all_until_;  // all pictures
  bool look_again_ = false;
  RecordingBlockedPages blocked_;
  base::TimeTicks last_plain_key_;
  base::TimeTicks last_move_;
  base::TimeTicks last_wheel_;
  std::optional<base::DictValue> resting_;  // a move that came too soon after another
  uint32_t last_surface_ = 0;
  int pictures_ = 0, dropped_ = 0, frozen_ = 0, uncovered_pictures_ = 0, actions_ = 0, held_ = 0, gave_up_ = 0;
  base::TimeDelta held_longest_, held_total_;
  base::ListValue marks_, pages_;
  std::string list_;

  std::vector<Wait> waits_;
  int wait_number_ = 0;
  // By the address of a tool's session, which is compared and called only from its own command.
  std::map<content::DevToolsAgentHostClientChannel*, std::deque<Command>> lines_;
  bool last_was_key_ = false;
  std::deque<Accessible> accessible_;

  base::OneShotTimer first_picture_;
  base::OneShotTimer write_list_;
  base::RepeatingTimer look_around_;
  base::RepeatingTimer look_at_disk_;
  base::RepeatingTimer tidy_;
  base::WeakPtrFactory<Impl> weak_{this};
};

PageRecorder::PageRecorder(base::FilePath folder) : impl_(std::make_unique<Impl>(std::move(folder))) {}
PageRecorder::~PageRecorder() = default;

void PageRecorder::Start(RecordingOptions options, Reply reply) {
  impl_->Start(std::move(options), std::move(reply));
}
base::DictValue PageRecorder::Pause() {
  return impl_->Pause();
}
base::DictValue PageRecorder::Resume() {
  return impl_->Resume();
}
void PageRecorder::Listen(bool pages, bool microphone) {
  impl_->Listen(pages, microphone);
}
base::DictValue PageRecorder::Mark(const std::string& name) {
  return impl_->Mark(name);
}
void PageRecorder::Stop(Reply reply) {
  impl_->Stop(std::move(reply));
}
void PageRecorder::Cancel(Reply reply) {
  impl_->Cancel(std::move(reply));
}
void PageRecorder::Restart(Reply reply) {
  impl_->Restart(std::move(reply));
}
void PageRecorder::SetChanged(base::RepeatingClosure changed) {
  impl_->SetChanged(std::move(changed));
}
void PageRecorder::Finish(const std::string& by, const std::string& id, RecordingEditOptions edit, RecordingLook look, Reply reply) {
  impl_->Finish(by, id, edit, std::move(look), std::move(reply));
}
base::DictValue PageRecorder::CancelFinish() {
  return impl_->CancelFinish();
}
base::DictValue PageRecorder::Status() const {
  return impl_->Status();
}
std::string PageRecorder::by() const {
  return impl_->by();
}
std::string PageRecorder::finishing() const {
  return impl_->finishing();
}
void PageRecorder::NoteOf(const std::string& id, base::DictValue more) {
  impl_->NoteOf(id, std::move(more));
}
void PageRecorder::List(const std::string& by, Reply reply) {
  impl_->List(by, std::move(reply));
}

gfx::Rect FilmedPartOf(BrowserWindowInterface* window) {
  BrowserView* const view = window ? BrowserView::GetBrowserViewForBrowser(window) : nullptr;
  if (!view || !view->multi_contents_view()) return gfx::Rect();
  TabStripModel* const model = window->GetTabStripModel();
  gfx::Rect all;
  for (content::WebContents* const page : PagesShownIn(window)) {
    // A Peek lies over its page, and may reach past it.
    if (model->GetIndexOfWebContents(page) != TabStripModel::kNoTab) all.Union(page->GetContainerBounds());
  }
  all.Intersect(view->multi_contents_view()->GetBoundsInScreen());
  return all;
}

std::vector<content::WebContents*> PagesShownIn(BrowserWindowInterface* window) {
  std::vector<content::WebContents*> pages;
  TabStripModel* const model = window ? window->GetTabStripModel() : nullptr;
  tabs::TabInterface* const active = model ? model->GetActiveTab() : nullptr;
  if (!active) return pages;
  std::vector<tabs::TabInterface*> shown = {active};
  if (const auto split = active->GetSplit()) {
    if (const split_tabs::SplitTabData* both = model->GetSplitData(*split)) shown = both->ListTabs();
  }
  for (tabs::TabInterface* tab : shown) {
    pages.push_back(tab->GetContents());
    if (content::WebContents* over = PeekPageOf(tab)) pages.push_back(over);
  }
  return pages;
}

}  // namespace crescent
