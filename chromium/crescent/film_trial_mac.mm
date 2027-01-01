// Copyright 2027 Crescent Authors. MIT License.
#include "crescent/film_trial.h"

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#import <CoreVideo/CoreVideo.h>

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/barrier_closure.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/token.h"
#include "base/values.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "components/tabs/public/tab_interface.h"
#include "components/viz/host/client_frame_sink_video_capturer.h"
#include "components/viz/host/host_frame_sink_manager.h"
#include "content/public/browser/crescent_film_hooks.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/devtools_agent_host_client_channel.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/peek.h"
#include "media/capture/mojom/video_capture_buffer.mojom.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/input/web_keyboard_event.h"
#include "third_party/blink/public/common/input/web_mouse_event.h"
#include "third_party/blink/public/common/input/web_mouse_wheel_event.h"
#include "third_party/inspector_protocol/crdtp/json.h"
#include "third_party/inspector_protocol/crdtp/protocol_core.h"
#include "third_party/inspector_protocol/crdtp/dispatch.h"
#include "ui/compositor/compositor.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/gpu_memory_buffer_handle.h"
#include "ui/views/widget/widget.h"

// Runs a block when the picture it hangs on is let go: the encoder is done with the surface, so the capturer may draw into it again.
@interface CrescentFilmRelease : NSObject
@property(nonatomic, copy) void (^whenGone)(void);
@end
@implementation CrescentFilmRelease
@synthesize whenGone = _whenGone;
- (void)dealloc {
  if (_whenGone) _whenGone();
}
@end

namespace crescent {
namespace {

constexpr char kSwitch[] = "crescent-film-trial";
// A bit over one turn of a 60 Hz screen.
constexpr base::TimeDelta kToScreen = base::Milliseconds(20);
constexpr base::TimeDelta kLongestWait = base::Milliseconds(300);

// --- The file ----------------------------------------------------------------

// One hardware H.264 encoder and one MP4, written in pieces as the film goes. Each picture stays until the next one's own time, however long that is.
class FilmFile {
 public:
  bool Open(const base::FilePath& path, const gfx::Size& size) {
    NSError* error = nil;
    writer_ = [[AVAssetWriter alloc] initWithURL:[NSURL fileURLWithPath:base::SysUTF8ToNSString(path.value())]
                                        fileType:AVFileTypeMPEG4
                                           error:&error];
    if (!writer_) return Fail(error);
    writer_.movieFragmentInterval = CMTimeMake(2, 1);
    NSDictionary* settings = @{
      AVVideoCodecKey : AVVideoCodecTypeH264,
      AVVideoWidthKey : @(size.width()),
      AVVideoHeightKey : @(size.height()),
      AVVideoEncoderSpecificationKey : @{@"RequireHardwareAcceleratedVideoEncoder" : @YES},
      AVVideoCompressionPropertiesKey : @{
        AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel,
        AVVideoQualityKey : @0.7,
        AVVideoMaxKeyFrameIntervalDurationKey : @5,
        AVVideoAllowFrameReorderingKey : @NO,
      },
      AVVideoColorPropertiesKey : @{
        AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2,
        AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
        AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2,
      },
    };
    input_ = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
    input_.expectsMediaDataInRealTime = YES;
    input_.mediaTimeScale = 90000;
    adaptor_ = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input_
                                                                                 sourcePixelBufferAttributes:nil];
    [writer_ addInput:input_];
    if (![writer_ startWriting]) return Fail(writer_.error);
    [writer_ startSessionAtSourceTime:kCMTimeZero];
    return true;
  }

  // False when the encoder had no room or the time did not move.
  bool Add(CVPixelBufferRef picture, base::TimeDelta at) {
    if (!input_.readyForMoreMediaData || at <= last_) return false;
    const bool added = [adaptor_ appendPixelBuffer:picture withPresentationTime:Time(at)];
    if (added) {
      last_ = at;
    } else {
      Fail(writer_.error);
    }
    return added;
  }

  void Close(base::TimeDelta end, base::OnceClosure done) {
    [writer_ endSessionAtSourceTime:Time(std::max(end, last_ + base::Milliseconds(33)))];
    [input_ markAsFinished];
    __block base::OnceClosure after = base::BindPostTaskToCurrentDefault(std::move(done));
    AVAssetWriter* writer = writer_;
    [writer finishWritingWithCompletionHandler:^{
      if (writer.status != AVAssetWriterStatusCompleted) LOG(ERROR) << "film: " << base::SysNSStringToUTF8(writer.error.description);
      std::move(after).Run();
    }];
  }

  const std::string& problem() const { return problem_; }

 private:
  static CMTime Time(base::TimeDelta at) { return CMTimeMake(at.InMicroseconds() * 9 / 100, 90000); }
  bool Fail(NSError* error) {
    problem_ = error ? base::SysNSStringToUTF8(error.description) : "unknown";
    LOG(ERROR) << "film: " << problem_;
    return false;
  }

  AVAssetWriter* __strong writer_;
  AVAssetWriterInput* __strong input_;
  AVAssetWriterInputPixelBufferAdaptor* __strong adaptor_;
  base::TimeDelta last_ = base::Microseconds(-1);
  std::string problem_;
};

// --- The recorder ------------------------------------------------------------

class FilmTrial;

// Hears when a filmed page opens another, moves to another process, or goes.
class PageWatch : public content::WebContentsObserver {
 public:
  PageWatch(FilmTrial* film, content::WebContents* page) : content::WebContentsObserver(page), film_(film) {}
  void RenderFrameHostChanged(content::RenderFrameHost* old_host, content::RenderFrameHost* new_host) override;
  void DidOpenRequestedURL(content::WebContents* new_contents, content::RenderFrameHost* source, const GURL& url,
                           const content::Referrer& referrer, WindowOpenDisposition disposition, ui::PageTransition transition,
                           bool started_from_context_menu, bool renderer_initiated) override;
  void WebContentsDestroyed() override;

 private:
  raw_ptr<FilmTrial> film_;
};

class FilmTrial : public viz::mojom::FrameSinkVideoConsumer {
 public:
  explicit FilmTrial(base::FilePath folder) : folder_(std::move(folder)) {
    look_.Start(FROM_HERE, base::Milliseconds(50), base::BindRepeating(&FilmTrial::LookForOrder, base::Unretained(this)));
  }

  content::WebContents* page() const { return page_watch_ ? page_watch_->web_contents() : nullptr; }

  // A filmed page opened this one in front: the film goes there.
  void PageOpened(content::WebContents* opened) {
    if (!session_ || !opened) return;
    // If it is a Peek, the film has been to it: showing its tab again later must not pull the film back.
    peek_seen_ = opened;
    Follow(opened, "opened");
  }
  void PageMoved() {
    if (session_) Aim();
  }
  void PageGone() {
    if (!session_) return;
    gone_ = true;
  }

 private:
  enum class State { kIdle, kStarting, kFilming, kPaused, kStopping };

  // --- Orders ---

  void LookForOrder() {
    Tick();
    if (looking_) return;
    looking_ = true;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock()},
        base::BindOnce(
            [](base::FilePath path) {
              std::string order;
              if (base::ReadFileToString(path, &order)) base::DeleteFile(path);
              return order;
            },
            folder_.Append("order")),
        base::BindOnce(&FilmTrial::Obey, base::Unretained(this)));
  }

  void Obey(const std::string& text) {
    looking_ = false;
    const std::vector<std::string> words = base::SplitString(text, " \n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    if (words.empty()) return;
    const std::string& order = words[0];
    if (order == "start" && state_ == State::kIdle) {
      session_ = words.size() > 1 && words[1] == "session";
      const bool bare = words.size() > 2 && words.back() == "bare";  // private fields as they are: to check the check
      Start(words.size() > (bare ? 3 : 2) ? words[2] : std::string(), !bare);
      return;
    }
    if (order == "pause" && state_ == State::kFilming) {
      state_ = State::kPaused;
      paused_at_ = base::TimeTicks::Now();
      Note("pause");
    } else if (order == "resume" && state_ == State::kPaused) {
      left_out_ += base::TimeTicks::Now() - paused_at_;
      state_ = State::kFilming;
      Note("resume");
      capturer_->RequestRefreshFrame();
    } else if (order == "stop" && (state_ == State::kFilming || state_ == State::kPaused)) {
      Stop();
      return;
    }
    Answer();
  }

  void Answer() {
    static constexpr auto kNames = std::to_array<const char*>({"idle", "starting", "filming", "paused", "stopping"});
    base::DictValue answer;
    answer.Set("state", kNames[static_cast<size_t>(state_)]);
    answer.Set("kind", session_ ? "session" : "window");
    answer.Set("seconds", Clock(base::TimeTicks::Now()).InSecondsF());
    answer.Set("width", size_.width());
    answer.Set("height", size_.height());
    answer.Set("pictures", pictures_);
    answer.Set("picturesDropped", dropped_);
    answer.Set("picturesHeldBackForScreenshots", frozen_);
    answer.Set("zeroCopy", zero_copy_);
    answer.Set("actions", actions_);
    answer.Set("held", held_);
    answer.Set("heldLongestMs", held_longest_.InMillisecondsF());
    answer.Set("heldTotalMs", held_total_.InMillisecondsF());
    answer.Set("heldGaveUp", gave_up_);
    answer.Set("follows", follows_);
    answer.Set("startedAtMs", started_wall_.InMillisecondsFSinceUnixEpoch());
    answer.Set("problem", file_ ? file_->problem() : problem_);
    Write("answer", base::WriteJson(answer).value_or("{}"), /*append=*/false);
  }

  void Write(const char* name, std::string text, bool append) {
    writes_->PostTask(FROM_HERE, base::BindOnce(
                                     [](base::FilePath path, std::string text, bool append) {
                                       if (append) {
                                         base::AppendToFile(path, text);
                                         return;
                                       }
                                       const base::FilePath part = path.AddExtension("part");
                                       base::WriteFile(part, text);
                                       base::Move(part, path);
                                     },
                                     folder_.Append(name), std::move(text), append));
  }

  // --- Start and stop ---

  void Start(const std::string& target, bool cover) {
    window_ = nullptr;
    content::WebContents* first = nullptr;
    if (!target.empty()) {
      if (auto host = content::DevToolsAgentHost::GetForId(target)) first = host->GetWebContents();
    }
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      if (first && window->GetTabStripModel()->GetIndexOfWebContents(first) == TabStripModel::kNoTab) return true;
      if (window->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL) return true;
      window_ = window->GetWeakPtr();
      return false;
    });
    if (!window_ && !first) {
      problem_ = "no window";
      Answer();
      return;
    }
    problem_.clear();
    if (!first) first = window_->GetTabStripModel()->GetActiveWebContents();
    state_ = State::kStarting;
    pictures_ = dropped_ = frozen_ = actions_ = held_ = gave_up_ = follows_ = 0;
    held_longest_ = held_total_ = left_out_ = base::TimeDelta();
    started_ = base::TimeTicks();
    size_ = gfx::Size();
    content_rect_ = gfx::Rect();
    zero_copy_ = true;
    page_watch_ = std::make_unique<PageWatch>(this, first);

    auto& hooks = content::GetCrescentFilmHooks();
    hooks.cover_private_fields = cover;
    hooks.on_input = base::BindRepeating(&FilmTrial::OnInput, base::Unretained(this));
    hooks.on_accessibility_action = base::BindRepeating(&FilmTrial::OnAccessibility, base::Unretained(this));
    hooks.on_tool_command = base::BindRepeating(&FilmTrial::OnToolCommand, base::Unretained(this));
    content::UpdateWebPreferencesForFilm();
    KeepDrawing(first);
    // Nothing is filmed before every frame has drawn without what its private fields hold.
    AfterDrawn(first, base::BindOnce(
                          [](FilmTrial* film) {
                            film->writes_->PostTaskAndReply(FROM_HERE,
                                                            base::BindOnce(
                                                                [](base::FilePath folder) {
                                                                  base::DeleteFile(folder.Append("film.mp4"));
                                                                  base::WriteFile(folder.Append("film.events.jsonl"), "");
                                                                },
                                                                film->folder_),
                                                            base::BindOnce(&FilmTrial::Begin, base::Unretained(film)));
                          },
                          base::Unretained(this)));
  }

  void Begin() {
    if (state_ != State::kStarting) return;
    if (!page()) {
      problem_ = "the page is gone";
      state_ = State::kIdle;
      Answer();
      return;
    }
    gfx::Size view = session_ ? page()->GetRenderWidgetHostView()->GetViewBounds().size() : Area()->size();
    const float scale = page()->GetRenderWidgetHostView()->GetDeviceScaleFactor();
    size_ = gfx::ScaleToRoundedSize(view, scale);
    size_ = gfx::Size(size_.width() / 2 * 2, size_.height() / 2 * 2);
    file_ = std::make_unique<FilmFile>();
    const base::FilePath path = folder_.Append("film.mp4");
    if (!file_->Open(path, size_)) {
      problem_ = file_->problem();
      file_.reset();
      state_ = State::kIdle;
      Unhook();
      Answer();
      return;
    }
    if (!session_) {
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
    capturer_->SetMinCapturePeriod(base::Hertz(30));
    capturer_->SetMinSizeChangePeriod(base::TimeDelta());
    capturer_->SetAutoThrottlingEnabled(false);
    capturer_->SetAnimationFpsLockIn(false, 1.f);
    capturer_->SetResolutionConstraints(size_, size_, /*use_fixed_aspect_ratio=*/true);
    state_ = State::kFilming;
    Aim();
    capturer_->Start(this, viz::mojom::BufferFormatPreference::kPreferMappableSharedImage);
    capturer_->RequestRefreshFrame();
  }

  void Stop() {
    const base::TimeDelta end = Clock(state_ == State::kPaused ? paused_at_ : base::TimeTicks::Now());
    Note("stop");
    state_ = State::kStopping;
    capturer_->StopAndResetConsumer();
    capturer_.reset();
    if (!session_ && Area() && Area()->layer()) {
      Area()->layer()->SetSubtreeCaptureId(viz::SubtreeCaptureId());
      if (made_layer_) Area()->DestroyLayer();
      made_layer_ = false;
    }
    Unhook();
    file_->Close(end, base::BindOnce(
                          [](FilmTrial* film) {
                            film->problem_ = film->file_->problem();
                            film->file_.reset();
                            film->state_ = State::kIdle;
                            film->Answer();
                          },
                          base::Unretained(this)));
  }

  void Unhook() {
    auto& hooks = content::GetCrescentFilmHooks();
    hooks.cover_private_fields = false;
    hooks.on_input.Reset();
    hooks.on_accessibility_action.Reset();
    hooks.on_tool_command.Reset();
    content::UpdateWebPreferencesForFilm();
    awake_.clear();
    page_watch_.reset();
    // Whatever still waits goes on now.
    for (auto& wait : std::exchange(waits_, {})) std::move(wait.go).Run();
  }

  views::View* Area() {
    BrowserWindowInterface* window = window_.get();
    BrowserView* view = window ? BrowserView::GetBrowserViewForBrowser(window) : nullptr;
    return view ? view->multi_contents_view() : nullptr;
  }

  // --- What is filmed ---

  void Aim() {
    if (!capturer_) return;
    viz::VideoCaptureTarget target;
    if (session_) {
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

  // Keeps a page drawing while it is filmed, in front or not.
  void KeepDrawing(content::WebContents* page) {
    if (!page) return;
    for (auto& [kept, hold] : awake_)
      if (kept.get() == page) return;
    awake_.emplace_back(page->GetWeakPtr(), page->IncrementCapturerCount(gfx::Size(), /*stay_hidden=*/false, /*stay_awake=*/true, /*is_activity=*/false));
  }

  void Follow(content::WebContents* page_now, const char* why) {
    if (page_now == page()) return;
    if (page_now->GetPrimaryMainFrame()->GetRenderWidgetHost() == nullptr) return;
    ++follows_;
    page_watch_ = std::make_unique<PageWatch>(this, page_now);
    gone_ = false;
    KeepDrawing(page_now);
    Aim();
    base::DictValue note;
    note.Set("why", why);
    Note("page", std::move(note));
    if (capturer_) capturer_->RequestRefreshFrame();
  }

  void Tick() {
    if (state_ != State::kFilming && state_ != State::kPaused) return;
    if (!window_) {
      if (state_ == State::kFilming || state_ == State::kPaused) Stop();
      return;
    }
    tabs::TabInterface* active = window_->GetTabStripModel()->GetActiveTab();
    content::WebContents* peek = active ? PeekPageOf(active) : nullptr;
    content::WebContents* shown = peek ? peek : active ? active->GetContents() : nullptr;
    if (!session_) {
      KeepDrawing(active ? active->GetContents() : nullptr);
      KeepDrawing(peek);
      if (shown && shown != shown_) {
        shown_ = shown;
        base::DictValue note;
        note.Set("why", peek ? "peek" : "shown");
        Note("page", std::move(note));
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

  // --- Pictures ---

  base::TimeDelta Clock(base::TimeTicks at) const {
    if (started_.is_null()) return base::TimeDelta();
    return at - started_ - left_out_ - (state_ == State::kPaused ? std::max(at - paused_at_, base::TimeDelta()) : base::TimeDelta());
  }

  void OnFrameCaptured(media::mojom::VideoBufferHandlePtr data, media::mojom::VideoFrameInfoPtr info, const gfx::Rect& content_rect,
                       mojo::PendingRemote<viz::mojom::FrameSinkVideoConsumerFrameCallbacks> callbacks) override {
    const base::TimeTicks taken = info->metadata.capture_begin_time.value_or(base::TimeTicks::Now());
    if (state_ != State::kFilming) return;
    const gfx::Size source = info->metadata.capture.source_size.value_or(gfx::Size());
    // A tool's screenshot of a whole page or of a part makes the page another size for a moment.
    if (base::TimeTicks::Now() < freeze_until_ && source != source_size_) {
      ++frozen_;
      return;
    }
    source_size_ = source;
    content_rect_ = content_rect;
    // Asked for a picture when nothing new has reached the screen yet, the capturer sends its last one again, in the same surface.
    bool again = false;
    if (data->is_gpu_memory_buffer_handle() && data->get_gpu_memory_buffer_handle().type == gfx::IO_SURFACE_BUFFER) {
      const IOSurfaceID surface = IOSurfaceGetID(data->get_gpu_memory_buffer_handle().io_surface().get());
      again = surface == last_surface_;
      last_surface_ = surface;
    }
    if (started_.is_null()) {
      started_ = taken;
      started_wall_ = base::Time::Now() - (base::TimeTicks::Now() - taken);
      Add(std::move(data), *info, base::TimeDelta(), std::move(callbacks));
      Note("start");
      Answer();
    } else if (Add(std::move(data), *info, Clock(taken), std::move(callbacks))) {
      ++pictures_;
    } else {
      ++dropped_;
    }
    for (size_t i = 0; i < waits_.size();) {
      // The same picture again counts only once what the page drew has had time to reach the screen.
      if (waits_[i].drawn.is_null() || taken < waits_[i].drawn + (again ? kToScreen : base::TimeDelta())) {
        ++i;
        continue;
      }
      base::OnceClosure go = std::move(waits_[i].go);
      waits_.erase(waits_.begin() + i);
      std::move(go).Run();
      i = 0;
    }
  }

  bool Add(media::mojom::VideoBufferHandlePtr data, const media::mojom::VideoFrameInfo& info, base::TimeDelta at,
           mojo::PendingRemote<viz::mojom::FrameSinkVideoConsumerFrameCallbacks> callbacks) {
    base::apple::ScopedCFTypeRef<CVPixelBufferRef> picture;
    if (data->is_gpu_memory_buffer_handle()) {
      // The surface the page was drawn into goes to the encoder as it is.
      const gfx::GpuMemoryBufferHandle handle = std::move(data->get_gpu_memory_buffer_handle());
      if (handle.type != gfx::IO_SURFACE_BUFFER) return false;
      if (CVPixelBufferCreateWithIOSurface(kCFAllocatorDefault, handle.io_surface().get(), nullptr, picture.InitializeInto()) != kCVReturnSuccess)
        return false;
      CrescentFilmRelease* release = [[CrescentFilmRelease alloc] init];
      auto keep = std::make_shared<mojo::PendingRemote<viz::mojom::FrameSinkVideoConsumerFrameCallbacks>>(std::move(callbacks));
      scoped_refptr<base::SequencedTaskRunner> here = base::SequencedTaskRunner::GetCurrentDefault();
      release.whenGone = ^{
        here->PostTask(FROM_HERE, base::DoNothingWithBoundArgs(keep));
      };
      CVBufferSetAttachment(picture.get(), CFSTR("CrescentFilmRelease"), (__bridge CFTypeRef)release, kCVAttachmentMode_ShouldNotPropagate);
    } else {
      zero_copy_ = false;
      problem_ = "the capturer sent shared memory";
      return false;
    }
    return file_->Add(picture.get(), at);
  }

  void OnNewCaptureVersion(const media::CaptureVersion&) override {}
  void OnFrameWithEmptyRegionCapture() override {}
  void OnStopped() override {}
  void OnLog(const std::string& message) override {}

  // --- Waiting for the page ---

  // Runs `go` once every frame of `page` has drawn what it has now, or after the longest wait.
  void AfterDrawn(content::WebContents* page, base::OnceClosure go) {
    auto shared = std::make_shared<base::OnceClosure>(std::move(go));
    auto once = base::BindRepeating(
        [](std::shared_ptr<base::OnceClosure> go) {
          if (*go) std::move(*go).Run();
        },
        shared);
    std::vector<content::RenderFrameHost*> frames;
    page->GetPrimaryMainFrame()->ForEachRenderFrameHost([&](content::RenderFrameHost* frame) {
      if (frame->IsRenderFrameLive() && (!frame->GetParent() || frame->GetParent()->GetRenderWidgetHost() != frame->GetRenderWidgetHost())) frames.push_back(frame);
    });
    base::RepeatingClosure each = base::BarrierClosure(frames.size(), once);
    for (content::RenderFrameHost* frame : frames)
      frame->InsertVisualStateCallback(base::BindOnce([](base::RepeatingClosure each, bool) { each.Run(); }, each));
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, once, kLongestWait);
  }

  struct Wait {
    int number;
    base::TimeTicks drawn;  // null until the page has drawn; then a picture from after it is enough
    base::OnceClosure go;
  };

  // Runs `go` once the film has a picture of `page` as it is now.
  void HoldForPicture(content::WebContents* page, base::OnceClosure go) {
    if (state_ != State::kFilming || !page) {
      std::move(go).Run();
      return;
    }
    const base::TimeTicks asked = base::TimeTicks::Now();
    const int number = ++wait_number_;
    waits_.push_back({number, base::TimeTicks(), base::BindOnce(
                                                     [](FilmTrial* film, base::TimeTicks asked, base::OnceClosure go) {
                                                       const base::TimeDelta took = base::TimeTicks::Now() - asked;
                                                       ++film->held_;
                                                       film->held_total_ += took;
                                                       film->held_longest_ = std::max(film->held_longest_, took);
                                                       std::move(go).Run();
                                                     },
                                                     base::Unretained(this), asked, std::move(go))});
    AfterDrawn(page, base::BindOnce(
                         [](FilmTrial* film, int number) {
                           for (Wait& wait : film->waits_)
                             if (wait.number == number) wait.drawn = base::TimeTicks::Now();
                           // Not at once: that would use up the next picture's turn on the old one.
                           base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
                               FROM_HERE,
                               base::BindOnce(
                                   [](FilmTrial* film, int number) {
                                     for (Wait& wait : film->waits_)
                                       if (wait.number == number && film->capturer_) return film->capturer_->RequestRefreshFrame();
                                   },
                                   base::Unretained(film), number),
                               kToScreen);
                         },
                         base::Unretained(this), number));
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(
            [](FilmTrial* film, int number) {
              for (size_t i = 0; i < film->waits_.size(); ++i) {
                if (film->waits_[i].number != number) continue;
                ++film->gave_up_;
                base::OnceClosure go = std::move(film->waits_[i].go);
                film->waits_.erase(film->waits_.begin() + i);
                std::move(go).Run();
                return;
              }
            },
            base::Unretained(this), number),
        kLongestWait);
  }

  // --- What tools do ---

  struct Command {
    base::WeakPtr<content::WebContents> page;
    bool hold;
    base::OnceClosure go;
  };

  void OnToolCommand(content::DevToolsAgentHostClientChannel* channel, base::span<const uint8_t> message, base::OnceClosure go) {
    Command command{nullptr, false, std::move(go)};
    const std::string_view bytes = base::as_string_view(message);
    const bool input = bytes.find("Input.") != std::string_view::npos;
    const bool shot = bytes.find("Page.captureScreenshot") != std::string_view::npos;
    const bool marks = bytes.find("Overlay.highlight") != std::string_view::npos;
    if (input || shot || marks || bytes.find("Page.navigate") != std::string_view::npos) {
      std::string json;
      crdtp::json::ConvertCBORToJSON(crdtp::SpanFrom(message), &json);
      const std::optional<base::DictValue> read = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
      const std::string* method = read ? read->FindString("method") : nullptr;
      const std::string* type = read ? read->FindStringByDottedPath("params.type") : nullptr;
      if (method) {
        content::WebContents* page_of_tool = channel->GetAgentHost()->GetWebContents();
        const bool acts = method->starts_with("Input.") || *method == "Page.navigate";
        if (acts && session_ && page_of_tool) Follow(page_of_tool, "a tool works here");
        if (*method == "Page.captureScreenshot" && InFilm(page_of_tool)) freeze_until_ = base::TimeTicks::Now() + base::Milliseconds(1500);
        if (method->starts_with("Overlay.highlight")) {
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
        HoldForPicture(next.page.get(), base::BindOnce(&FilmTrial::RunLine, base::Unretained(this), channel));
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

  void OnAccessibility(content::WebContents* page_of_tool, const gfx::Rect& box, bool press, base::OnceClosure go) {
    if (session_ && page_of_tool && press) Follow(page_of_tool, "a tool works here");
    if (!InFilm(page_of_tool)) {
      std::move(go).Run();
      return;
    }
    HoldForPicture(page_of_tool, base::BindOnce(
                                     [](FilmTrial* film, base::WeakPtr<content::WebContents> page, gfx::Rect box, bool press, base::OnceClosure go) {
                                       if (page) {
                                         base::DictValue note;
                                         film->Place(note, page.get(), gfx::PointF(box.CenterPoint()));
                                         const gfx::RectF at = film->InPicture(page.get(), gfx::RectF(box));
                                         note.Set("r", base::ListValue().Append(at.x()).Append(at.y()).Append(at.width()).Append(at.height()));
                                         note.Set("via", "accessibility");
                                         ++film->actions_;
                                         film->Note(press ? "press" : "focus", std::move(note));
                                       }
                                       std::move(go).Run();
                                     },
                                     base::Unretained(this), page_of_tool->GetWeakPtr(), box, press, std::move(go)));
  }

  // --- The list of what was done ---

  bool InFilm(content::WebContents* page_now) {
    if (!page_now) return false;
    if (session_) return page_now == page();
    if (!window_) return false;
    TabStripModel* model = window_->GetTabStripModel();
    if (model->GetIndexOfWebContents(page_now) != TabStripModel::kNoTab) return page_now->GetVisibility() != content::Visibility::HIDDEN;
    return model->GetActiveTab() && PeekPageOf(model->GetActiveTab()) == page_now;
  }

  // A box in a page's view, in the film's pixels.
  gfx::RectF InPicture(content::WebContents* page_now, gfx::RectF box) {
    gfx::Size view;
    if (session_) {
      view = page_now->GetRenderWidgetHostView()->GetViewBounds().size();
    } else if (Area()) {
      const gfx::Rect area = Area()->GetBoundsInScreen();
      const gfx::Rect bounds = page_now->GetRenderWidgetHostView()->GetViewBounds();
      box.Offset(bounds.x() - area.x(), bounds.y() - area.y());
      view = area.size();
    }
    if (view.IsEmpty()) return box;
    const float x = float{1} * content_rect_.width() / view.width(), y = float{1} * content_rect_.height() / view.height();
    return gfx::RectF(content_rect_.x() + box.x() * x, content_rect_.y() + box.y() * y, box.width() * x, box.height() * y);
  }

  void Place(base::DictValue& note, content::WebContents* page_now, gfx::PointF at) {
    const gfx::RectF spot = InPicture(page_now, gfx::RectF(at, gfx::SizeF()));
    note.Set("x", spot.x());
    note.Set("y", spot.y());
  }

  void OnInput(content::RenderWidgetHost* widget, const blink::WebInputEvent& event) {
    using Type = blink::WebInputEvent::Type;
    const Type type = event.GetType();
    const char* kind = type == Type::kMouseDown      ? "down"
                       : type == Type::kMouseUp      ? "up"
                       : type == Type::kMouseMove    ? "move"
                       : type == Type::kMouseWheel   ? "wheel"
                       : type == Type::kRawKeyDown   ? "key"
                       : type == Type::kKeyDown      ? "key"
                       : type == Type::kTouchStart   ? "down"
                       : type == Type::kTouchEnd     ? "up"
                                                     : nullptr;
    if (!kind) return;
    content::WebContents* from = content::GetWebContentsOfWidget(widget);
    if (!InFilm(from) || !widget->GetView()) return;
    base::DictValue note;
    if (blink::WebInputEvent::IsMouseEventType(type) || type == Type::kMouseWheel) {
      const auto& mouse = static_cast<const blink::WebMouseEvent&>(event);
      Place(note, from, widget->GetView()->TransformPointToRootCoordSpaceF(mouse.PositionInWidget()));
      if (type == Type::kMouseDown) note.Set("clicks", mouse.ClickCount());
    } else if (type == Type::kRawKeyDown || type == Type::kKeyDown) {
      // Only that a key was pressed: what was typed is nobody's business.
      const int code = static_cast<const blink::WebKeyboardEvent&>(event).windows_key_code;
      if (code == 13) note.Set("name", "Enter");
      if (code == 9) note.Set("name", "Tab");
      if (code == 27) note.Set("name", "Escape");
    }
    std::string via = "person";
    if (event.GetModifiers() & blink::WebInputEvent::kFromDebugger) {
      via = "debugging protocol";
    } else if (NSEvent* now = NSApp.currentEvent; now.CGEvent) {
      const int64_t sender = CGEventGetIntegerValueField(now.CGEvent, kCGEventSourceUnixProcessID);
      if (sender > 0 && sender != getpid()) via = "process " + base::NumberToString(sender);
    }
    note.Set("via", via);
    if (type == Type::kMouseDown) ++actions_;
    Note(kind, std::move(note));
  }

  void Note(const char* kind, base::DictValue note = base::DictValue()) {
    note.Set("t", Clock(base::TimeTicks::Now()).InSecondsF());
    note.Set("k", kind);
    note.Set("wall", base::Time::Now().InMillisecondsFSinceUnixEpoch());
    Write("film.events.jsonl", base::WriteJson(note).value_or("{}") + "\n", /*append=*/true);
  }

  const base::FilePath folder_;
  const scoped_refptr<base::SequencedTaskRunner> writes_ = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()});
  base::RepeatingTimer look_;
  bool looking_ = false;

  State state_ = State::kIdle;
  bool session_ = false;
  base::WeakPtr<BrowserWindowInterface> window_;
  std::unique_ptr<PageWatch> page_watch_;
  bool gone_ = false;
  bool made_layer_ = false;
  viz::SubtreeCaptureId area_id_;
  viz::FrameSinkId aimed_;
  raw_ptr<content::WebContents, DisableDanglingPtrDetection> shown_ = nullptr;      // compared only
  raw_ptr<content::WebContents, DisableDanglingPtrDetection> peek_seen_ = nullptr;  // compared only
  std::vector<std::pair<base::WeakPtr<content::WebContents>, base::ScopedClosureRunner>> awake_;

  std::unique_ptr<viz::ClientFrameSinkVideoCapturer> capturer_;
  std::unique_ptr<FilmFile> file_;
  gfx::Size size_;
  gfx::Size source_size_;
  gfx::Rect content_rect_;
  base::TimeTicks started_;
  base::Time started_wall_;
  base::TimeTicks paused_at_;
  base::TimeDelta left_out_;
  base::TimeTicks freeze_until_;
  std::string problem_;
  bool zero_copy_ = true;
  IOSurfaceID last_surface_ = 0;
  int pictures_ = 0, dropped_ = 0, frozen_ = 0, actions_ = 0, held_ = 0, gave_up_ = 0, follows_ = 0;
  base::TimeDelta held_longest_, held_total_;

  std::vector<Wait> waits_;
  int wait_number_ = 0;
  std::map<content::DevToolsAgentHostClientChannel*, std::deque<Command>> lines_;
  bool last_was_key_ = false;
};

void PageWatch::RenderFrameHostChanged(content::RenderFrameHost* old_host, content::RenderFrameHost* new_host) {
  if (new_host->IsInPrimaryMainFrame()) film_->PageMoved();
}

void PageWatch::DidOpenRequestedURL(content::WebContents* new_contents, content::RenderFrameHost* source, const GURL& url,
                                    const content::Referrer& referrer, WindowOpenDisposition disposition, ui::PageTransition transition,
                                    bool started_from_context_menu, bool renderer_initiated) {
  if (disposition == WindowOpenDisposition::kNewForegroundTab || disposition == WindowOpenDisposition::kNewPopup ||
      disposition == WindowOpenDisposition::kNewWindow)
    film_->PageOpened(new_contents);  // deletes this
}

void PageWatch::WebContentsDestroyed() {
  film_->PageGone();
}

}  // namespace

void StartFilmTrialIfAsked() {
  static FilmTrial* film = [] {
    const base::FilePath folder = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath(kSwitch);
    return folder.empty() ? nullptr : new FilmTrial(folder);
  }();
  (void)film;
}

}  // namespace crescent
