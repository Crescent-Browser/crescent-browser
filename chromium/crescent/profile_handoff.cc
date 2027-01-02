// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/crash_recovery.h"
#include "crescent/sidebar_list_scroll.h"
#include "crescent/profile_handoff.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/logging.h"
#include "base/files/file_path.h"
#include "base/scoped_observation.h"
#include "build/build_config.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/no_destructor.h"
#include "base/task/single_thread_task_runner.h"
#include "crescent/memory_relief.h"
#include "crescent/profile_delete.h"
#include "crescent/profile_restoring.h"
#include "crescent/quick_window.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/lifetime/browser_close_manager.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/sessions/exit_type_service.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/browser.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/webui_url_constants.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/first_pull_gate.h"
#endif
#include "components/viz/common/frame_timing_details.h"
#include "content/public/browser/web_contents.h"
#include "ui/compositor/compositor.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_selection.h"
#include "crescent/space_pager_policy.h"
#include "crescent/space_row.h"
#include "crescent/space_theme_editor.h"
#include "crescent/space_picture_policy.h"
#include "crescent/prism_views.h"
#include "crescent/themes.h"
#include "base/i18n/rtl.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h"
#include "chrome/browser/ui/views/tabs/common/tab_strip_view.h"
#include "chrome/browser/ui/views/tabs/common/tab_view.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/linear_animation.h"
#include "ui/gfx/geometry/cubic_bezier.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/views/controls/scroll_view.h"
#include "base/task/sequenced_task_runner.h"
#include "components/viz/common/frame_sinks/copy_output_request.h"
#include "url/gurl.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_conversions.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/image/image_skia_rep.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_tracker.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_utils.h"
#include <functional>
#include "components/sessions/core/session_id.h"
#if BUILDFLAG(IS_WIN)
#include "ui/aura/window.h"
#endif
#include "ui/base/base_window.h"
#include "ui/base/idle/idle.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/events/event.h"
#include "ui/events/event_target.h"
#include "ui/events/event_handler.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/widget/widget.h"
#if BUILDFLAG(IS_MAC)
#include "ui/base/cocoa/appkit_utils.h"
#endif

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;

// Windows hidden by a hand-off, by session id, so a session rebuild records
// them too.
std::set<SessionID>& HiddenWindows() {
  static base::NoDestructor<std::set<SessionID>> hidden;
  return *hidden;
}

void MarkHidden(BrowserWindowInterface* browser, bool hidden) {
  if (hidden) HiddenWindows().insert(browser->GetSessionID());
  else if (!HiddenWindows().erase(browser->GetSessionID())) return;
  if (auto* service = SessionServiceFactory::GetForProfileIfExisting(browser->GetProfile()))
    service->AddWindowExtraData(browser->GetSessionID(), kHandedOffWindowKey, hidden ? "1" : "0");
}

// What one switch between Profiles did, step by step, and when (milliseconds since the click). Each switch has its own trace,
// carried by its Selection and its swap, so two switches that overlap (A to B, then B to C before B has presented) never
// close or silence each other's. A trace is settled once: when its swap ends, or when the switch is dropped (the trace is
// destroyed with it). A switch slower than kSlowSwitchLogMs writes one line to the log, in every build, so a live run says
// where the time went: whether the target Profile's window was there (window-hidden) or had to be made (no-window-*,
// profile-loaded, window-opened), what the source's picture took (capture-start..capture-done), what the selection took
// (shown..applied: the Space switch), and when the target presented (layout-done, target-presented, source-hidden). Counts and
// step names only: no titles, IDs or URLs.
struct SwitchTrace {
  SwitchTrace() : start(base::TimeTicks::Now()) { Live().push_back(this); }
  SwitchTrace(const SwitchTrace&) = delete;
  SwitchTrace& operator=(const SwitchTrace&) = delete;
  ~SwitchTrace() { Finish("dropped"); }

  // The traces that have begun and are not settled.
  static std::vector<SwitchTrace*>& Live() {
    static base::NoDestructor<std::vector<SwitchTrace*>> live;
    return *live;
  }
  void Step(const char* what) {
    if (finished || steps.size() >= 600) return;
    if (!steps.empty()) steps += ' ';
    steps += what;
    steps += '@';
    steps += base::NumberToString((base::TimeTicks::Now() - start).InMilliseconds());
  }
  // Settles the trace (once): the log line when it was slow, and the work that waited for the switch to present
  // (RunAfterSwitchPresented) is posted, a moment later, so the first frame is not in its way.
  void Finish(const char* outcome) {
    if (finished) return;
    finished = true;
    std::erase(Live(), this);
    const int64_t total = (base::TimeTicks::Now() - start).InMilliseconds();
    if (total >= kSlowSwitchLogMs) LOG(INFO) << "CrescentSpaceSwitch slow total=" << total << "ms " << outcome << " " << steps;
    for (base::OnceClosure& task : std::exchange(after, {}))
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, std::move(task), base::Milliseconds(kAfterPresentationMs));
  }

  base::TimeTicks start;
  std::string steps;
  bool finished = false;
  SessionID target = SessionID::InvalidValue();  // The window the switch shows (once known).
  std::vector<base::OnceClosure> after;
};

bool SwitchInFlight() { return !SwitchTrace::Live().empty(); }

void TraceSwitch(const char* what, SwitchTrace* trace = nullptr) {
  if (trace) trace->Step(what);
#if !defined(OFFICIAL_BUILD)
  // Local QA only (the switch of crescent-trace-space-slide): when each step of a swipe's switch runs. No titles, IDs or URLs.
  static const bool trace_flag = base::CommandLine::ForCurrentProcess()->HasSwitch("crescent-trace-space-slide");
  if (trace_flag) LOG(INFO) << "CrescentSpaceSwitch " << base::TimeTicks::Now().since_origin().InMicroseconds() << " " << what;
#endif
}

void HideWithoutAnimation(BrowserWindowInterface* browser) {
  // An instant swap: the shown window already covers this one, so skip
  // macOS's shrink-and-fade hide animation.
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  views::Widget* widget = view ? view->GetWidget() : nullptr;
  if (widget) widget->SetVisibilityChangedAnimationsEnabled(false);
  browser->GetWindow()->Hide();
  if (widget) widget->SetVisibilityChangedAnimationsEnabled(true);
}

// The same for showing: a window that was hidden otherwise zooms in again (AppKit's open animation), which reads as the
// window closing and reopening.
void ShowWithoutAnimation(BrowserWindowInterface* browser, bool activate = true) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  base::WeakPtr<views::Widget> widget = view && view->GetWidget() ? view->GetWidget()->GetWeakPtr() : nullptr;
  if (widget) widget->SetVisibilityChangedAnimationsEnabled(false);
  if (activate) browser->GetWindow()->Show();  // Also activates.
  else browser->GetWindow()->ShowInactive();
  if (widget) widget->SetVisibilityChangedAnimationsEnabled(true);
}

views::Widget* WidgetOf(BrowserWindowInterface* browser) {
  auto* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  return view ? view->GetWidget() : nullptr;
}

// Whether Crescent is the app the person is in: on Windows, whether the window in front is one of this process.
bool CrescentIsActiveApp() {
#if BUILDFLAG(IS_MAC)
  return ui::IsActiveApplication();
#elif BUILDFLAG(IS_WIN)
  return IsForegroundApp();
#else
  return true;
#endif
}

// Whether the window, or a window of its own (a dialog or bubble it owns), is the key window. A dialog or bubble on the
// source being key leaves the source itself inactive, and then nothing would be key after the swap.
bool HoldsKey(BrowserWindowInterface* browser) {
  views::Widget* widget = WidgetOf(browser);
  if (!widget) return browser->GetWindow()->IsActive();
  if (widget->IsActive()) return true;
  for (views::Widget* owned : views::Widget::GetAllOwnedWidgets(widget->GetNativeView())) {
    if (owned->IsActive()) return true;
  }
  return false;
}

PictureRect ToPictureRect(const gfx::Rect& rect) { return {rect.x(), rect.y(), rect.width(), rect.height()}; }
gfx::Rect ToGfxRect(const PictureRect& rect) { return gfx::Rect(rect.x, rect.y, rect.width, rect.height); }

// Windows keeps "maximized" as a state of the window, apart from its size; elsewhere the bounds say it all.
bool IsMaximizedState(ui::BaseWindow* window) {
#if BUILDFLAG(IS_WIN)
  return window->IsMaximized();
#else
  return false;
#endif
}

// Brings `browser` to the planned state and bounds (PlanWindowState).
// A change of state runs the system's and other code's handlers, which may close the window.
void ApplyWindowPlace(base::WeakPtr<BrowserWindowInterface> browser, const WindowStatePlan& plan, const gfx::Rect& bounds) {
  if (!browser) return;
  ui::BaseWindow* window = browser->GetWindow();
  base::WeakPtr<views::Widget> widget;
#if BUILDFLAG(IS_WIN)
  if (views::Widget* shown = plan.changes_state() ? WidgetOf(browser.get()) : nullptr) widget = shown->GetWeakPtr();  // Windows would animate the change.
#endif
  if (widget) widget->SetVisibilityChangedAnimationsEnabled(false);
  if (plan.restore) {
    if (window->IsMinimized()) window->Restore();
    if (browser && IsMaximizedState(window)) window->Restore();  // Un-minimizing may bring the maximized state back.
  }
  if (browser && plan.set_bounds) window->SetBounds(bounds);
  if (browser && plan.maximize) window->Maximize();
  if (widget) widget->SetVisibilityChangedAnimationsEnabled(true);
}

// What is left of giving `to` the place of `from` once `to` is shown. Only Windows leaves anything: a change of state is made on
// a window that is shown (activating a hidden one leaves its page without the keyboard) but cloaked, so no other size is seen.
struct PlaceTaken {
  base::OnceClosure once_shown;
  base::ScopedClosureRunner uncloak;
};

// Gives `to` the place of `from`: its bounds, and on Windows its maximized state.
PlaceTaken TakeWindowPlace(BrowserWindowInterface* from, BrowserWindowInterface* to) {
  ui::BaseWindow* source = from->GetWindow();
  ui::BaseWindow* target = to->GetWindow();
  WindowStateFacts facts;
  facts.target_minimized = target->IsMinimized();
#if BUILDFLAG(IS_WIN)
  facts.source_minimized = source->IsMinimized();
  facts.source_maximized = source->IsMaximized() || (facts.source_minimized && IsMinimizedFromMaximized(source->GetNativeWindow()));
  facts.target_maximized = target->IsMaximized();
  facts.same_bounds = target->GetBounds() == source->GetBounds();
  facts.same_place = target->GetRestoredBounds() == source->GetRestoredBounds() &&
                     (facts.source_minimized || facts.same_bounds);
#endif
  const WindowStatePlan plan = PlanWindowState(facts);
  gfx::Rect bounds = plan.use_restored_bounds ? source->GetRestoredBounds() : source->GetBounds();
  if (plan.maximize && !facts.source_minimized) {
    const gfx::Rect work_area = display::Screen::Get()->GetDisplayMatching(source->GetBounds()).work_area();
    bounds = ToGfxRect(RectToMaximizeFrom(ToPictureRect(bounds), ToPictureRect(work_area)));
  }
  PlaceTaken taken;
#if BUILDFLAG(IS_WIN)
  if (plan.changes_state()) {
    SetWindowCloaked(target->GetNativeWindow(), true);
    taken.uncloak.ReplaceClosure(base::BindOnce([](base::WeakPtr<BrowserWindowInterface> shown) {
      if (shown) SetWindowCloaked(shown->GetWindow()->GetNativeWindow(), false);
    }, to->GetWeakPtr()));
    taken.once_shown = base::BindOnce(&ApplyWindowPlace, to->GetWeakPtr(), plan, bounds);
    return taken;
  }
#endif
  ApplyWindowPlace(to->GetWeakPtr(), plan, bounds);
  return taken;
}

// The window a hand-off last put in front (it may be showing still, or its swap may be waiting on its first frame).
base::WeakPtr<BrowserWindowInterface>& FrontWindow() {
  static base::NoDestructor<base::WeakPtr<BrowserWindowInterface>> front;
  return *front;
}

// Which Profile's window was in front, kept in a small file next to Local State: after a crash the session files may not
// say which of the hidden windows was shown (their marks are only written out every few seconds), and then every
// Profile's window would be restored on screen at once.
constexpr char kFrontProfileFile[] = "Crescent Front Profile";
std::optional<std::string>& FrontProfileName() {
  static base::NoDestructor<std::optional<std::string>> name;
  return *name;
}
base::FilePath FrontProfilePath() {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  return manager ? manager->user_data_dir().AppendASCII(kFrontProfileFile) : base::FilePath();
}
std::string ProfileDirectoryName(BrowserWindowInterface* browser) {
  return browser->GetProfile()->GetPath().BaseName().AsUTF8Unsafe();
}
void RememberFront(BrowserWindowInterface* browser) {
  if (!browser) return;
  FrontWindow() = browser->GetWeakPtr();
  const base::FilePath file = FrontProfilePath();
  const std::string name = ProfileDirectoryName(browser);
  if (file.empty() || name.empty() || FrontProfileName() == name) return;
  FrontProfileName() = name;
  // One sequence, so quick swaps are written in order; atomically (a temporary file, then a rename), so a crash never
  // leaves half a name. Not at the lowest priority: on a busy computer that waited for minutes, and after a crash the
  // window of an earlier Profile came back.
  static base::NoDestructor<scoped_refptr<base::SequencedTaskRunner>> writer(base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN}));
  (*writer)->PostTask(FROM_HERE, base::BindOnce([](base::FilePath path, std::string content) {
                     base::ImportantFileWriter::WriteFileAtomically(path, content);
                   }, file, name));
}

bool IsHandOffWindow(BrowserWindowInterface* browser);

// Which Profiles' first restore of the run is under way (their windows arrive together), and which have had it. The crash
// rule (ShouldHideAfterCrash) applies to the first only: the exit type stays "crashed" all run, so a window the person
// closes and asks for again is not a startup.
std::set<std::string>& OpenRestores() {
  static base::NoDestructor<std::set<std::string>> open;
  return *open;
}
std::set<std::string>& SpentRestores() {
  static base::NoDestructor<std::set<std::string>> spent;
  return *spent;
}
void EndFirstRestoreSoon(const std::string& profile) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce([](std::string name) {
                   OpenRestores().erase(name);
                   SpentRestores().insert(name);
                 }, profile),
      base::Milliseconds(kFirstRestoreWindowMs));
}
bool ClaimFirstRestore(const std::string& profile) {
  if (SpentRestores().contains(profile)) return false;
  if (OpenRestores().insert(profile).second) EndFirstRestoreSoon(profile);
  return true;
}

// Session restore, or the start after a crash, is bringing windows of `profile` back. (Not ProfileIsRestoring: an import that
// was cut short can hold that one for the whole run, and the person's own clicks count then.)
bool RestoresWindows(const Profile* profile) {
  return SessionRestore::IsRestoring(profile) || CrashPinsRestoreActive(profile->GetPath().AsUTF8Unsafe());
}

#if !BUILDFLAG(IS_MAC)
// The hidden windows that are on screen because a page of theirs asks whether to leave, while the browser is quitting: in the order they came. Until that is settled they count as hidden still, so
// that a quit that goes on leaves the next start with the window the person had in front.
std::vector<Window>& AskingWindows() {
  static base::NoDestructor<std::vector<Window>> asking;
  return *asking;
}
#endif

// Records the front Profile whenever the person shows or activates a window (the Profile picker, the Dock, a click), not
// only on a hand-off: after a crash, a Profile they opened this way is the one in front. A Profile's own first restore
// is left out (the session restore activates windows too, and that is not their choice).
class FrontActivationObserver : public BrowserCollectionObserver {
 public:
  void OnBrowserActivated(BrowserWindowInterface* browser) override {
#if !BUILDFLAG(IS_MAC)
    if (!AskingWindows().empty()) return;  // a page's question brought it up, not the person (SettleAskingWindows)
#endif
    if (!IsHandOffWindow(browser)) return;
    const std::string name = ProfileDirectoryName(browser);
    const std::optional<base::TimeDelta> since = SinceOpenedAtStart(browser->GetProfile()->GetPath().AsUTF8Unsafe());
    if (!ActivationIsThePersons(OpenRestores().contains(name), SpentRestores().contains(name), since ? std::optional<int64_t>(since->InMilliseconds()) : std::nullopt)) return;
    // On Windows a window is active as soon as it is shown, which the restore does before it calls RestoreHandedOffWindow:
    // the hidden Profile's window would count as the one in front, and stay on screen beside the other.
    if (!SpentRestores().contains(name) && RestoresWindows(browser->GetProfile())) return;
    RememberFront(browser);
  }
};
void ObserveActivations() {
  static base::NoDestructor<FrontActivationObserver> observer;
  static base::NoDestructor<base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver>> observation(
      observer.get());
  if (!observation->IsObserving()) observation->Observe(GlobalBrowserCollection::GetInstance());
}

bool IsHandOffWindow(BrowserWindowInterface* browser) {
  return browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
         !browser->GetProfile()->IsOffTheRecord();
}

// A normal window of `path` other than `exclude`; one this feature hid
// earlier (still holding that Profile's pages) is preferred.
BrowserWindowInterface* FindWindowFor(const base::FilePath& path,
                                      BrowserWindowInterface* exclude) {
  BrowserWindowInterface* visible = nullptr;
  for (auto* browser : GetAllBrowserWindowInterfaces()) {
    if (browser == exclude || !IsHandOffWindow(browser) ||
        browser->GetProfile()->GetPath() != path) {
      continue;
    }
    if (!browser->GetWindow()->IsVisible()) return browser;
    if (!visible) visible = browser;
  }
  return visible;
}

using SelectCallback = base::OnceCallback<void(BrowserWindowInterface*)>;
struct Selection {
  SelectCallback apply;
  std::shared_ptr<const SpaceIconSelection> ticket;
  // Runs when the switch is over: at once for a switch in the same window; for another Profile's window, once the old
  // one is hidden (or the switch was dropped). The swipe keeps its picture over the old lists until then, so they never
  // show again between the slide-out and the swap.
  base::ScopedClosureRunner settled;
  // This switch's own trace (made when the hand-off starts).
  std::shared_ptr<SwitchTrace> trace;
  bool superseded() const { return ticket && ticket->superseded; }
};

// The source's picture, if its sidebar changed since the last one (defined with the pager, below). `done` runs when
// it is stored, at once if nothing needs taking.
void CaptureBeforeHide(BrowserWindowInterface* source, std::shared_ptr<SwitchTrace> trace, base::OnceClosure done);

// One step to the next Space of `from` (another Profile's window, a Space of this one); `settled` runs when it is over
// (Selection::settled).
void StepSpaceThen(BrowserWindowInterface* from, int direction, base::OnceClosure settled);

// The same to a given Space (the swipe commits to the one it previewed); `settled` as above.
void HandOffToProfileThen(BrowserWindowInterface* from, const base::FilePath& profile, const std::string& space_id,
                          SelectCallback done, base::OnceClosure settled);

// Ends a swap: hides the window the other one took over from. `once` is shared by the frame callback and the timeout.
struct SwapOnce {
  bool done = false;
  bool activate_target = true;
  base::ScopedClosureRunner settled;
  std::shared_ptr<SwitchTrace> trace;
};
void FinishSwap(std::shared_ptr<SwapOnce> once, Window from, Window target) {
  if (once->done) return;
  once->done = true;
  // The last thing, on every way out: this switch's trace is settled (its log line, and the work that waited for it).
  base::ScopedClosureRunner end_trace(base::BindOnce([](std::shared_ptr<SwitchTrace> trace) { if (trace) trace->Finish("done"); }, once->trace));
  base::ScopedClosureRunner settle(std::move(once->settled));  // After the hide, on every way out.
  TraceSwitch("swap-finish", once->trace.get());
  if (!from || !target || from.get() == target.get()) return;
  // Another switch may have made `from` the front window again meanwhile; that one hides what it should.
  if (!MayHideAfterSwap(FrontWindow().get() == from.get())) return;
  const bool from_was_last_active = GlobalBrowserCollection::GetInstance()->GetLastActiveBrowser() == from.get();
  HideWithoutAnimation(from.get());
  // Recorded so a restart restores it hidden too.
  MarkHidden(from.get(), true);
  TraceSwitch("source-hidden", once->trace.get());
  // The target is the last active browser from here on (menu commands and new windows go to it, not to the hidden source),
  // also when the swap left it inactive because another Crescent window was key.
  if (FrontWindow().get() == target.get() && !target->GetWindow()->IsActive() &&
      ShouldActivateAfterSwap(once->activate_target, from_was_last_active, CrescentIsActiveApp()))
    target->GetWindow()->Activate();
}

// Hides `from` once `target` has put a frame on screen with its new bounds and Space (or after a short time out), so
// the desktop, or the target's black first paint, never shows between the two.
void HideSourceWhenPresented(Window from, Window target, bool wait, bool activate_target, base::ScopedClosureRunner settled,
                             std::shared_ptr<SwitchTrace> trace) {
  auto once = std::make_shared<SwapOnce>();
  once->trace = std::move(trace);
  once->activate_target = activate_target;
  once->settled = std::move(settled);
  ui::Compositor* compositor = nullptr;
  if (wait && target) {
    auto* widget = WidgetOf(target.get());
    // The new bounds are laid out before the frame is asked for, so the frame that presents is of them, not an older one
    // already on its way (the request is for the next frame submitted after it).
    if (widget) widget->LayoutRootViewIfNecessary();
    TraceSwitch("layout-done", once->trace.get());
    compositor = widget ? widget->GetCompositor() : nullptr;
  }
  if (!compositor) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&FinishSwap, once, from, target));
    return;
  }
  TraceSwitch("frame-requested", once->trace.get());
  compositor->RequestSuccessfulPresentationTimeForNextFrame(base::BindOnce(
      [](std::shared_ptr<SwapOnce> once, Window from, Window target, const viz::FrameTimingDetails&) {
        TraceSwitch("target-presented", once->trace.get());
        // Not from inside the compositor's presentation callback: hiding a window runs its own compositor's teardown.
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                                    base::BindOnce(&FinishSwap, once, from, target));
      },
      once, from, target));
  compositor->ScheduleFullRedraw();  // A frame is due even if nothing else changed.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce(&FinishSwap, once, from, target), base::Milliseconds(kFirstFrameTimeoutMs));
}

void FinishTakeOver(Window from, Selection select, Window target_weak) {
  BrowserWindowInterface* target = target_weak.get();
  if (!target || select.superseded()) return;
  TraceSwitch("capture-done", select.trace.get());
  if (select.trace) select.trace->target = target->GetSessionID();
  ui::BaseWindow* window = target->GetWindow();
  const bool cross = from && from.get() != target;
  bool wait = false;
  bool stack = false;
  bool activate = true;
  PlaceTaken taken;
  if (cross) {
    ui::BaseWindow* source = from->GetWindow();
    WindowSwapFacts facts;
    facts.source_visible = source->IsVisible();
    facts.source_minimized = source->IsMinimized();
    facts.source_fullscreen = source->IsFullscreen();
    facts.target_fullscreen = window->IsFullscreen();
    // The key window may be a dialog or bubble of the source: the source is not "active" then, yet the target must be.
    facts.source_active = CrescentIsActiveApp() && HoldsKey(from.get());
    if (ShouldCopyBounds(facts)) taken = TakeWindowPlace(from.get(), target);
    if (!target_weak) return;  // Its bounds changed at once, and whoever watches them may have closed it.
    wait = ShouldAwaitFirstFrame(facts);
    stack = ShouldStackAboveSource(facts);
    activate = ShouldActivateTarget(facts);
    TraceSwitch("bounds-set", select.trace.get());
  }
  // In the source's place: directly above it, so a window that was above the source stays above, and the key window
  // stays the key window. Otherwise (fullscreen, or nothing on screen to take the place of) shown in front, as a window is.
  views::Widget* source_widget = stack ? WidgetOf(from.get()) : nullptr;
  views::Widget* target_widget = source_widget ? WidgetOf(target) : nullptr;
  // Each step below can run code that closes either window; with the target gone, the source stays as it is.
  if (source_widget && target_widget) {
    ShowWithoutAnimation(target, /*activate=*/false);
    if (taken.once_shown) std::move(taken.once_shown).Run();
    source_widget = target_weak ? WidgetOf(from.get()) : nullptr;
    target_widget = source_widget ? WidgetOf(target_weak.get()) : nullptr;
    if (target_widget) target_widget->StackAboveWidget(source_widget);
    TraceSwitch("stacked", select.trace.get());
    taken.uncloak.RunAndReset();
    if (activate && target_weak) window->Activate();
  } else {
    ShowWithoutAnimation(target);  // Also activates.
    if (taken.once_shown) std::move(taken.once_shown).Run();
    taken.uncloak.RunAndReset();
    activate = true;
  }
  if (!target_weak) return;
  TraceSwitch("shown", select.trace.get());
  RememberFront(target);
  MarkHidden(target, false);
  if (select.apply) std::move(select.apply).Run(target);
  if (!target_weak) return;
  TraceSwitch("applied", select.trace.get());
  // The window may have been left with a Create a Space panel of its own that is gone: a draft with no panel in any window of its Profile is removed.
  SweepOrphanDraftsSoon(target->GetProfile()->GetPath());
  if (!cross) return;  // `select` goes out of scope: the switch is settled.
  // Hidden, not closed: its tabs stay loaded.
  HideSourceWhenPresented(from, target_weak, wait, activate, std::move(select.settled), std::move(select.trace));
}

void TakeOver(Window from, Selection select, BrowserWindowInterface* target) {
  if (!target || select.superseded()) return;
  Window target_weak = target->GetWeakPtr();
  if (from && from.get() != target) {
    // The picture of the window about to be hidden, so a later swipe toward its Space shows how it looked when left.
    // Taken before the target covers it; usually there is nothing to take (the swipe or the click slide took it).
    TraceSwitch("hand-off", select.trace.get());
    auto trace = select.trace;
    CaptureBeforeHide(from.get(), std::move(trace), base::BindOnce(&FinishTakeOver, from, std::move(select), target_weak));
    return;
  }
  FinishTakeOver(from, std::move(select), target_weak);
}

struct Stop {
  base::FilePath profile;
  std::string space;  // Empty for a Profile that is not loaded yet.
  bool operator==(const Stop&) const = default;
};

// Every Space of every Profile, in the footer switcher's order (the shared row,
// crescent/space_row.h).
std::vector<Stop> Stops() {
  std::vector<Stop> stops;
  for (auto& entry : CurrentSpaceRow()) stops.push_back({std::move(entry.profile), std::move(entry.space)});
  return stops;
}

int CurrentStop(BrowserWindowInterface* browser, const std::vector<Stop>& stops) {
  const base::FilePath path = browser->GetProfile()->GetPath();
  const std::string space = ActiveSpace(browser);
  int profile_index = -1;
  for (size_t i = 0; i < stops.size(); ++i) {
    if (stops[i].profile != path) continue;
    if (stops[i].space == space) return static_cast<int>(i);
    if (profile_index < 0) profile_index = static_cast<int>(i);
  }
  return profile_index;
}

// What a Space's lists last looked like, so the pager can show the
// neighbouring Space beside the content while it follows the fingers. Taken
// from the lists' own layers (their sliding transform doesn't show in it), per
// Profile and Space, a few at a time. Geometry rules: space_picture_policy.h.
struct SpacePicture {
  struct Part {
    gfx::ImageSkia image;  // At the screen's scale: it draws at its own DIP size.
    gfx::Rect bounds;      // x in the sidebar's coordinates; y counted from the top of the lists below the Favorites.
  };
  std::vector<Part> parts;
  int sidebar_width = 0;   // The sidebar's width and the scale it was taken at; a picture of another size is not drawn.
  float scale = 0;
  uint64_t signature = 0;  // Of the window's tabs then: the same signature means it is still right.
  uint64_t taken = 0;      // When, in pictures taken; the oldest goes first.
};
std::map<std::string, SpacePicture>& SpacePictures() {
  static base::NoDestructor<std::map<std::string, SpacePicture>> pictures;
  return *pictures;
}
std::string SpacePictureKey(const base::FilePath& profile, const std::string& space) {
  return profile.AsUTF8Unsafe() + "|" + space;
}
// A picture is a sidebar's lists at screen scale, a few megabytes.
constexpr size_t kMaxSpacePictures = 8;

class SwipeHandler;
// Every window's pager, so the pictures are given back only while none of them is using them.
std::set<SwipeHandler*>& LiveSwipeHandlers() {
  static base::NoDestructor<std::set<SwipeHandler*>> handlers;
  return *handlers;
}
// The Mac is short of memory (crescent/memory_relief.h): the pictures kept for swipes go, and are taken again the next
// time a window arrives at a Space. False, to be asked again soon, while a swipe, a slide or a picture being taken is
// using them.
bool ReleaseSpacePictures();

// Draws a neighbouring Space's picture; moved sideways by its layer.
class SpacePictureView : public views::View {
  METADATA_HEADER(SpacePictureView, views::View)

 public:
  struct Placed {
    gfx::ImageSkia image;
    gfx::Point at;  // In this view's coordinates.
  };
  SpacePictureView() {
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    SetCanProcessEventsWithinSubtree(false);
    GetViewAccessibility().SetIsIgnored(true);
  }
  void SetParts(std::vector<Placed> parts) {
    parts_ = std::move(parts);
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    // At the image's own DIP size, never stretched into another rectangle.
    for (const auto& part : parts_) canvas->DrawImageInt(part.image, part.at.x(), part.at.y());
  }

 private:
  std::vector<Placed> parts_;
};
BEGIN_METADATA(SpacePictureView)
END_METADATA

// The Space pager (space_pager_policy.h). Owned by SidebarSwipe and installed
// as a pre-target handler on the sidebar, so it also sees scrolls aimed at
// the tab lists. A sideways swipe moves the Space's content (the pinned and
// Today lists' scroll contents, as layer transforms: no layout runs while it
// follows the fingers); on release it settles on Arc's curve, switching the
// Space halfway (the old content slides out, the new one in from the other
// side). With Reduce Motion it steps once past a threshold, without motion.
class SwipeHandler : public ui::EventHandler, public gfx::AnimationDelegate {
 public:
  explicit SwipeHandler(BrowserWindowInterface* browser)
      : window_(browser->GetWeakPtr()) {
    LiveSwipeHandlers().insert(this);
    RegisterMemoryRelief(ReliefKind::kSpacePictures, base::BindRepeating(&ReleaseSpacePictures));
  }
  ~SwipeHandler() override { LiveSwipeHandlers().erase(this); }

  // Whether a swipe, a slide, a slide-in or an animation of this window is running, from its state right now.
  bool GestureRunning() const {
    return tracking_ || animation_.is_animating() || click_offset_.has_value() || incoming_;
  }

  // Destroys the neighbour view when it is idle and not on screen: its picture holds the bitmaps the map's pictures share,
  // and a hidden layer does not repaint, so emptying it would leave the last paint record (with the images) in the view's
  // paint cache. The next swipe makes it again (ShowNeighbour). A visible one, or one of a window mid-gesture, stays: it
  // keeps its own references to the images it draws, and goes on a later signal. Never waits and never reports busy.
  void DropPictureView() {
    auto* clip = clip_.view();
    if (!clip || !SpaceClipMayBeDestroyed(clip->GetVisible(), GestureRunning())) return;
    if (clip->parent()) clip->parent()->RemoveChildViewT(clip);  // Takes the picture with it; both trackers go null.
    neighbour_ = 0;
    unplaced_ = 0;
  }

  static SwipeHandler* ForWindow(BrowserWindowInterface* window);
  SpaceSlideState StateForTesting() const { return {.sliding = animation_.is_animating(), .queued = queued_for_testing_}; }

  Selection IconSelection(const base::FilePath& profile, const std::string& space) {
    const auto stops = Stops();
    const auto target = std::ranges::find_if(stops, [&](const Stop& stop) {
      return stop.profile == profile && stop.space == space;
    });
    const int direction = SpaceIconDirection(CurrentStop(window_.get(), stops),
                                              target - stops.begin(), stops.size());
    const auto previous = click_offset_;
    // Drop posted gesture steps before switching.
    weak_.InvalidateWeakPtrs();
    idle_.Stop();
    tracking_ = fired_ = false;
    if (animation_.is_animating() || offset_ != 0 || click_offset_) {
      animation_.Stop();
      Shift(0);
    }
    click_offset_.reset();
    offset_ = 0;
    incoming_ = false;
    return {base::BindOnce(&SelectIconTarget, space, direction, previous),
            NewSpaceIconSelection(pending_icon_)};
  }

  void SupersedeIconSelection() { SupersedeSpaceIconSelection(pending_icon_); }

  // A picture of this window's Space as it is now, unless the last one is still right. Returns what gives up on the
  // picture being taken when the caller stops waiting for it (empty when nothing is taken): its bitmaps go at
  // once and its result is thrown away if it arrives late.
  base::OnceClosure TakePicture(base::OnceClosure done) {
    const std::shared_ptr<CaptureJob> job = Capture(std::move(done));
    if (!job) return base::OnceClosure();
    return base::BindOnce([](std::shared_ptr<CaptureJob> given_up) { AbandonCapture(*given_up); }, job);
  }

  void CancelIconSlide() {
    if (!click_offset_) return;
    animation_.Stop();
    Shift(0);
    click_offset_.reset();
    incoming_ = false;
  }

  void OnScrollEvent(ui::ScrollEvent* event) override {
    if (event->type() != ui::EventType::kScroll || !window_ || !SwipeMayTake(event->target())) return;
    // Restore the lists before routing this very event to the pager or list.
    CancelIconSlide();
    const float dx = event->x_offset();
    const float dy = event->y_offset();
    // Momentum after a swipe never moves or steps again.
    const auto momentum = event->momentum_phase();
    if (momentum == ui::EventMomentumPhase::INERTIAL_UPDATE || momentum == ui::EventMomentumPhase::BEGAN) {
      if (tracking_ || fired_ || animation_.is_animating()) event->SetHandled();
      return;
    }
    const bool phased = event->scroll_event_phase() != ui::ScrollEventPhase::kNone;
    if (event->scroll_event_phase() == ui::ScrollEventPhase::kBegan && !tracking_) fired_ = false;
    if (event->scroll_event_phase() == ui::ScrollEventPhase::kEnd) {
      if (tracking_) {
        event->SetHandled();
        Release();
      }
      return;
    }
    if (!tracking_) {
      // Leave vertical scrolling (the tab list) alone.
      if (dx == 0 || std::abs(dx) <= 2 * std::abs(dy) || fired_ || animation_.is_animating()) {
        if (fired_ || animation_.is_animating()) event->SetHandled();
        return;
      }
      if (!Begin()) return;
    }
    event->SetHandled();
    // Wheel scrolls carry no phases; a short pause ends the gesture (and the
    // next one may start). A trackpad's gesture ends with its last phase.
    if (!phased) {
      idle_.Start(FROM_HERE, base::Milliseconds(gfx::Animation::PrefersReducedMotion() ? 300 : 120),
                  base::BindOnce(&SwipeHandler::WheelEnded, base::Unretained(this)));
    }
    travel_ += dx;
    if (gfx::Animation::PrefersReducedMotion()) {
      if (std::abs(travel_) >= kReducedMotionThreshold) {
        tracking_ = false;
        fired_ = true;
        Step(travel_ > 0 ? -1 : 1);
      }
      return;
    }
    const double offset = SpacePagerOffset(travel_, width_, has_previous_, has_next_);
    const base::TimeTicks now = base::TimeTicks::Now();
    // A flick needs a trackpad's stream: two samples apart in time. A wheel's
    // ticks have no speed, so a wheel goes on only past the distance.
    if (const double ms = (now - last_time_).InMillisecondsF(); phased && samples_ > 0 && ms >= 4) {
      // Smoothed, so one late event doesn't decide a flick.
      velocity_ = 0.6 * ((offset - offset_) / ms) + 0.4 * velocity_;
    }
    ++samples_;
    last_time_ = now;
    offset_ = offset;
    Shift(offset_);
  }

#if BUILDFLAG(IS_WIN)
  // The same swipe from Windows' wheel messages (SpaceWheelGesture, space_pager_policy.h).
  void OnMouseEvent(ui::MouseEvent* event) override {
    if (event->type() != ui::EventType::kMousewheel || !window_ || event->IsControlDown() || event->IsShiftDown()) return;
    // A wheel event no view has handled is sent again for every parent of the view under the pointer: it counts once.
    static constexpr char kSeen[] = "crescent_space_swipe";
    if (event->properties() && event->properties()->contains(kSeen)) return;
    event->SetProperty(kSeen, {});
    if (!SwipeMayTake(event->target())) return;
    CancelIconSlide();
    const auto* wheel = event->AsMouseWheelEvent();
    const int64_t time = event->time_stamp().since_origin().InMilliseconds();
    static SpaceWheelGesture gesture;
    // Not the rest of a swipe that something else ended.
    if (gesture.following() && !gesture.idle(time) && !tracking_) gesture.Spend(time);
    const SpaceWheelResult result = gesture.Add(wheel->x_offset(), wheel->y_offset(), time);
    if (result.use == SpaceWheelUse::kLeave) return;
    if (result.use == SpaceWheelUse::kTake) {
      event->SetHandled();
    } else if (result.use == SpaceWheelUse::kNotch) {
      event->SetHandled();
      StepOnce(result.direction);
    } else if (!tracking_ && animation_.is_animating()) {  // Nor a new one while the last still slides.
      event->SetHandled();
      gesture.Spend(time);
    } else if (tracking_ || Begin()) {
      event->SetHandled();
      travel_ = result.travel;
      if (gfx::Animation::PrefersReducedMotion()) {
        if (std::abs(travel_) >= kReducedMotionThreshold) {
          tracking_ = false;
          gesture.Spend(time);
          Step(travel_ > 0 ? -1 : 1);
        }
      } else {
        offset_ = SpacePagerOffset(travel_, width_, has_previous_, has_next_);
        Shift(offset_);
        // Windows does not say when the fingers lift, and momentum looks like them: past the distance that goes on to a Space
        // the swipe goes on at once.
        if (SpacePagerTarget(offset_, /*velocity=*/0, width_, has_previous_, has_next_) != 0) {
          gesture.Spend(time);
          Release();
          return;
        }
      }
      // Short of it, a pause springs back.
      idle_.Start(FROM_HERE, base::Milliseconds(SpaceWheelMetrics().pause_ms),
                  base::BindOnce(&SwipeHandler::WheelEnded, base::Unretained(this)));
    } else {
      gesture.Leave();
    }
  }
#endif

  // gfx::AnimationDelegate:
  void AnimationProgressed(const gfx::Animation* animation) override {
    if (click_offset_ && (!window_ || !window_->GetWindow()->IsVisible() ||
                         !Strip() || !Strip()->IsDrawn() || Sidebar()->IsCollapsing() ||
                         ActiveSpace(window_.get()) != click_space_)) {
      CancelIconSlide();
      return;
    }
    const double t = curve_.Solve(animation->GetCurrentValue());
    Shift(from_ + (to_ - from_) * t);
  }
  void AnimationEnded(const gfx::Animation* animation) override {
    Shift(to_);
    if (click_offset_) {
      click_offset_.reset();
      incoming_ = false;
      // A switch by click has settled: remember how this Space looks (the lists stopped moving).
      Capture();
      return;
    }
    if (direction_ == 0) {
      incoming_ = false;
      if (to_ == 0) Capture();  // Settled: remember how this Space looks.
      Settled();
      return;
    }
    TraceSwitch("slide-ended");
    const int direction = std::exchange(direction_, 0);
    stepping_since_ = base::TimeTicks::Now();
    if (neighbour_ == direction) {
      // The neighbour's picture covers the lists: switch under it, then show
      // the real lists in its place.
      Step(direction, base::BindOnce(&SwipeHandler::Arrived, weak_.GetWeakPtr()));
      return;
    }
    // No picture yet: the old content is out; switch, then bring the new
    // content in from the other side. (Should the switch be called off, the old
    // content comes back the same way.)
    Step(direction, base::BindOnce(&SwipeHandler::SlideIn, weak_.GetWeakPtr(), direction));
  }

 private:
  static constexpr float kReducedMotionThreshold = 60;

  // Whether a swipe over `target` is the pager's to read.
  bool SwipeMayTake(ui::EventTarget* target) {
    // Over the sidebar footer (its padding included) a sideways swipe scrolls
    // the Space icons instead.
    for (auto* view = static_cast<views::View*>(target); view; view = view->parent()) {
      if (view->GetID() == kSidebarFooterViewID) return false;
    }
    // The Library covers the lists: the Space swipe is not for it, and one that was
    // already tracking is called off by its last phase as usual.
    if (IsInLibraryPanel(static_cast<views::View*>(target))) {
      if (tracking_) {  // a swipe the Library took over from: the lists settle back
        idle_.Stop();
        animation_.Stop();
        tracking_ = false;
        Shift(0);
      }
      return false;
    }
    return true;
  }

#if BUILDFLAG(IS_WIN)
  // A wheel's tick: one Space, with the slide of a swipe that went on to it.
  void StepOnce(int direction) {
    if (tracking_) return;
    // One more tick, or one back, while the lists still slide: it is stepped once they have settled.
    if (animation_.is_animating() || (!stepping_since_.is_null() && base::TimeTicks::Now() - stepping_since_ < base::Seconds(2))) {
      queued_step_ = direction;
      ++queued_for_testing_;
      return;
    }
    queued_step_ = 0;
    if (!Begin()) return;
    tracking_ = false;
    if (!(direction < 0 ? has_previous_ : has_next_)) return;
    if (gfx::Animation::PrefersReducedMotion()) {
      Step(direction);
      return;
    }
    const double to = direction < 0 ? width_ : -width_;
    Animate(0, to, direction, SpacePagerDuration(0, to, width_) / 2);
  }
#endif

  static void SelectIconTarget(std::string space, int direction, std::optional<double> previous,
                               BrowserWindowInterface* target) {
    auto* pager = ForWindow(target);
    if (pager) pager->CancelIconSlide();
    if (!space.empty() && !SwitchSpace(target, space)) return;
    if (pager && (space.empty() || ActiveSpace(target) == space))
      pager->StartIconSlide(direction, previous);
  }

  void StartIconSlide(int direction, std::optional<double> previous) {
    auto* sidebar = Sidebar();
    auto* strip = Strip();
    const bool visible = sidebar && sidebar->width() > 0 && !sidebar->IsCollapsing() &&
                         strip && strip->IsDrawn() && window_->GetWindow()->IsVisible();
    if (!ShouldSlideSpace(direction, gfx::Animation::PrefersReducedMotion(), visible) ||
        base::i18n::IsRTL() || tracking_ || animation_.is_animating()) return;
    click_space_ = ActiveSpace(window_.get());
    width_ = sidebar->width();
    click_offset_ = SpaceSlideStart(direction, width_, previous);
    incoming_ = true;
    Shift(*click_offset_);  // Apply before the switch task yields its first frame.
    Animate(*click_offset_, 0, 0, SpacePagerDuration(*click_offset_, 0, width_));
  }

  bool Begin() {
    auto* view = BrowserView::GetBrowserViewForBrowser(window_.get());
    if (!view || !view->crescent_sidebar()) return false;
    width_ = view->crescent_sidebar()->width();
    has_previous_ = CanStepSpace(window_.get(), -1);
    has_next_ = CanStepSpace(window_.get(), 1);
    if (width_ <= 0 || (!has_previous_ && !has_next_)) return false;
    tracking_ = true;
    travel_ = offset_ = velocity_ = 0;
    samples_ = 0;
    last_time_ = base::TimeTicks::Now();
    // Nothing is read back on the first frame while the last picture of this Space is still right.
    Capture();
    neighbour_ = 0;
    unplaced_ = 0;
    incoming_ = false;
    const auto stops = Stops();
    FindNeighbour(stops, -1, previous_key_, previous_look_, previous_stop_);
    FindNeighbour(stops, 1, next_key_, next_look_, next_stop_);
    return true;
  }

  // The stop `direction` away from this window's Space: its picture key and,
  // when its Profile is loaded, its look.
  // The stop itself is kept too: the swipe commits to it, if it is still there.
  void FindNeighbour(const std::vector<Stop>& stops, int direction, std::string& key,
                     std::optional<ThemeTokens>& look, std::optional<Stop>& stop) {
    key.clear();
    look.reset();
    stop.reset();
    const auto next = NextSpaceStop(CurrentStop(window_.get(), stops), direction, static_cast<int>(stops.size()));
    if (next) stop = stops[*next];
    if (!next || stops[*next].space.empty()) return;
    key = SpacePictureKey(stops[*next].profile, stops[*next].space);
    auto* manager = g_browser_process->profile_manager();
    if (Profile* profile = manager ? manager->GetProfileByPath(stops[*next].profile) : nullptr)
      look = SpaceThemeTokens(profile, stops[*next].space);
  }

  VerticalTabStripRegionView* Sidebar() {
    auto* view = window_ ? BrowserView::GetBrowserViewForBrowser(window_.get()) : nullptr;
    return view ? view->crescent_sidebar() : nullptr;
  }

  // The lists, in the sidebar's coordinates: from the top of the pinned list below the Favorites (they stay put) to
  // the bottom of the Today list, and the device scale they paint at.
  struct Lists {
    gfx::Rect box;
    int top = 0;
    float scale = 1;
    bool valid = false;
  };
  Lists CurrentLists() {
    Lists lists;
    auto* sidebar = Sidebar();
    auto* strip = sidebar ? Strip() : nullptr;
    if (!strip) return lists;
    bool first = true;
    for (views::ScrollView* scroll : {strip->pinned_tabs_scroll_view(), strip->unpinned_tabs_scroll_view()}) {
      views::View* contents = scroll ? scroll->contents() : nullptr;
      if (!contents || !contents->layer() || !scroll->GetVisible()) continue;
      const gfx::Rect whole = views::View::ConvertRectToTarget(scroll, sidebar, gfx::Rect(scroll->size()));
      // The sidebar's one list scroller (crescent/sidebar_list_scroll.h) shows only part of this box: what shows is what a picture takes.
      gfx::Rect bounds = whole;
      if (views::ScrollView* list = SidebarListScrollOf(scroll))
        bounds.Intersect(views::View::ConvertRectToTarget(list, sidebar, list->GetLocalBounds()));
      int top = bounds.y();
      if (scroll == strip->pinned_tabs_scroll_view())
        top = ListsTopIn(ListsTop(whole.y(), scroll->GetVisibleRect().y(), FavoritesBottom(contents)), bounds.y());
      const gfx::Rect below(bounds.x(), top, bounds.width(), std::max(0, bounds.bottom() - top));
      // A section the list shows none of (scrolled away, or only its Favorites showing) is no place to anchor the lists at.
      if (below.IsEmpty()) continue;
      if (first) {
        lists.top = top;
        lists.scale = contents->layer()->device_scale_factor();
        first = false;
      }
      lists.box.Union(below);
    }
    lists.valid = !first && !lists.box.IsEmpty() && lists.scale > 0;
    return lists;
  }

  // What the sidebar shows, as far as a picture of it would differ: tabs, titles, which is active, scroll offsets.
  uint64_t Signature() {
    uint64_t signature = SignatureStart();
    auto* model = window_ ? window_->GetTabStripModel() : nullptr;
    if (model) {
      signature = FoldSignature(signature, static_cast<uint64_t>(model->count()));
      signature = FoldSignature(signature, static_cast<uint64_t>(model->active_index() + 1));
      for (int i = 0; i < model->count(); ++i) {
        auto* contents = model->GetWebContentsAt(i);
        signature = FoldSignature(signature, contents ? std::hash<std::u16string>()(contents->GetTitle()) : 0);
        signature = FoldSignature(signature, model->IsTabPinned(i) ? 1 : 0);
      }
    }
    signature = FoldSignature(signature, std::hash<std::string>()(window_ ? ActiveSpace(window_.get()) : std::string()));
    if (auto* sidebar = Sidebar()) signature = FoldSignature(signature, static_cast<uint64_t>(sidebar->width()));
    if (auto* strip = Strip()) {
      // How far the one list scroller above the strip's two is scrolled, and how much of it shows.
      if (views::ScrollView* list = SidebarListScrollOf(strip)) {
        const gfx::Rect shown = list->GetVisibleRect();
        signature = FoldSignature(signature, static_cast<uint64_t>(shown.y() + 1));
        signature = FoldSignature(signature, static_cast<uint64_t>(shown.height() + 1));
      }
      for (views::ScrollView* scroll : {strip->pinned_tabs_scroll_view(), strip->unpinned_tabs_scroll_view()}) {
        if (!scroll) continue;
        const gfx::Rect visible = scroll->GetVisibleRect();
        signature = FoldSignature(signature, static_cast<uint64_t>(visible.y() + 1));
        // A resize, or a folder collapsed or opened, changes how tall the lists and their window are, and every row's
        // place: those too, or a picture of the old layout would be taken for the present one.
        signature = FoldSignature(signature, static_cast<uint64_t>(visible.height() + 1));
        if (views::View* contents = scroll->contents()) {
          signature = FoldSignature(signature, static_cast<uint64_t>(contents->height() + 1));
          signature = FoldLayout(signature, contents, 0);
        }
      }
    }
    return signature;
  }

  // Every visible row's place and size, a few levels down (the layout of what a picture shows).
  static uint64_t FoldLayout(uint64_t signature, views::View* view, int depth) {
    for (views::View* child : view->children()) {
      if (!child->GetVisible()) continue;
      const gfx::Rect bounds = child->bounds();
      signature = FoldSignature(signature, static_cast<uint64_t>(bounds.y() + 1));
      signature = FoldSignature(signature, static_cast<uint64_t>(bounds.x() + 1));
      signature = FoldSignature(signature, static_cast<uint64_t>(bounds.height() + 1));
      signature = FoldSignature(signature, static_cast<uint64_t>(bounds.width() + 1));
      if (depth < 2) signature = FoldLayout(signature, child, depth + 1);
    }
    return signature;
  }

  // One picture being taken (the lists' parts arrive one by one).
  struct CaptureJob {
    std::string key;
    SpacePicture picture;
    int remaining = 0;
    bool valid = true;
    bool finished = false;
    bool abandoned = false;  // Nobody waits for it any more: it holds no bitmaps and is not stored if it ends.
    std::vector<base::OnceClosure> waiters;
  };
  // Gives up on a picture that has not ended: its bitmaps go at once, a result that comes later is not read, and what
  // waits for it is told now (the waiters are run at most once, whoever runs them).
  static void AbandonCapture(CaptureJob& job) {
    if (job.finished || job.abandoned) return;
    job.abandoned = true;
    job.picture.parts.clear();
    for (auto& waiter : std::exchange(job.waiters, {}))
      if (waiter) std::move(waiter).Run();
  }

  static void FinishCapture(const std::shared_ptr<CaptureJob>& finished_job) {
    finished_job->finished = true;
    if (finished_job->valid && !finished_job->abandoned && !finished_job->picture.parts.empty()) {
      static uint64_t taken = 0;
      finished_job->picture.taken = ++taken;
      auto& pictures = SpacePictures();
      if (pictures.size() >= kMaxSpacePictures && !pictures.contains(finished_job->key)) {
        pictures.erase(std::min_element(pictures.begin(), pictures.end(), [](const auto& left, const auto& right) {
          return left.second.taken < right.second.taken;
        }));
      }
      pictures[finished_job->key] = std::move(finished_job->picture);
    } else {
      // Not stored (a part failed, nobody waits any more, or nothing was drawn): the parts that did arrive go now, not
      // when the job is next replaced.
      finished_job->picture.parts.clear();
    }
    for (auto& waiter : std::exchange(finished_job->waiters, {}))
      if (waiter) std::move(waiter).Run();
  }

  // Pictures of this Space's lists: the pinned list below the Favorites (they stay put) and the Today list, as far as
  // each shows now. Skipped when the last picture of this Space is still right (same tabs, scroll and size), so a swipe
  // starts without a readback. `done` runs once it is stored, at once when nothing is taken. Returns the picture being
  // taken, null when none is.
  std::shared_ptr<CaptureJob> Capture(base::OnceClosure done = base::OnceClosure()) {
    auto* sidebar = Sidebar();
    auto* strip = sidebar ? Strip() : nullptr;
    const Lists lists = strip && window_ ? CurrentLists() : Lists();
    if (!lists.valid) {
      if (done) std::move(done).Run();
      return nullptr;
    }
    const std::string key = SpacePictureKey(window_->GetProfile()->GetPath(), ActiveSpace(window_.get()));
    const uint64_t signature = Signature();
    const auto existing = SpacePictures().find(key);
    if (existing != SpacePictures().end() &&
        PictureIsFresh(existing->second.signature, signature,
                       PictureFitsSidebar(existing->second.sidebar_width, existing->second.scale, sidebar->width(), lists.scale))) {
      if (done) std::move(done).Run();
      return nullptr;
    }
    if (job_ && !job_->finished && !job_->abandoned && job_->key == key && job_->picture.signature == signature) {
      if (done) job_->waiters.push_back(std::move(done));
      return job_;
    }
    auto job = std::make_shared<CaptureJob>();
    job->key = key;
    job->picture.sidebar_width = sidebar->width();
    job->picture.scale = lists.scale;
    job->picture.signature = signature;
    if (done) job->waiters.push_back(std::move(done));
    job_ = job;
    // Every picture has a bounded life: one that has not ended by then is given up on, whoever asked for it.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce([](std::weak_ptr<CaptureJob> late) { if (auto pending = late.lock()) AbandonCapture(*pending); }, std::weak_ptr<CaptureJob>(job)),
        base::Milliseconds(kPictureLifeMs));
    struct Request {
      raw_ptr<views::View> contents;
      PictureCopyPlan plan;  // The area in the contents' coordinates, DIP.
      gfx::Rect stored;
    };
    std::vector<Request> requests;
    for (views::ScrollView* scroll : {strip->pinned_tabs_scroll_view(), strip->unpinned_tabs_scroll_view()}) {
      views::View* contents = scroll ? scroll->contents() : nullptr;
      if (!contents || !contents->layer() || !scroll->GetVisible()) continue;
      gfx::Rect area = scroll->GetVisibleRect();  // In the contents' coordinates.
      // As far as the sidebar's one list scroller shows it (crescent/sidebar_list_scroll.h): the strip's two never overflow in theirs.
      if (views::ScrollView* list = SidebarListScrollOf(scroll))
        area.Intersect(views::View::ConvertRectToTarget(list, contents, list->GetLocalBounds()));
      if (scroll == strip->pinned_tabs_scroll_view()) area.Subtract(gfx::Rect(0, 0, contents->width(), FavoritesBottom(contents)));
      if (area.IsEmpty()) continue;
      // Where that area shows in the sidebar, then counted from the lists' top.
      gfx::Rect bounds = views::View::ConvertRectToTarget(scroll, sidebar, gfx::Rect(scroll->size()));
      bounds = gfx::Rect(bounds.x(), bounds.y() + (area.y() - scroll->GetVisibleRect().y()), area.width(), area.height());
      requests.push_back({contents, PlanPictureCopy(ToPictureRect(area), lists.scale),
                          ToGfxRect(StorePicturePart(ToPictureRect(bounds), lists.top))});
    }
    job->remaining = static_cast<int>(requests.size());
    if (requests.empty()) {
      FinishCapture(job);
      return nullptr;  // Already over: nothing to give up on.
    }
    for (const Request& item : requests) {
      auto request = std::make_unique<viz::CopyOutputRequest>(
          viz::CopyOutputRequest::ResultFormat::RGBA, viz::CopyOutputRequest::ResultDestination::kSystemMemory,
          base::BindOnce(
              [](std::shared_ptr<CaptureJob> work, gfx::Rect stored, float scale, std::unique_ptr<viz::CopyOutputResult> result) {
                if (!work->abandoned) {  // A picture given up on keeps no bitmaps.
                  auto scoped = result->ScopedAccessSkBitmap();
                  const SkBitmap bitmap = scoped.GetOutScopedBitmap();
                  if (bitmap.readyToDraw() && CopyHasRequestedSize(bitmap.width(), bitmap.height(), scale, ToPictureRect(stored))) {
                    work->picture.parts.push_back({gfx::ImageSkia::CreateFromBitmap(bitmap, scale), stored});
                  } else {
                    work->valid = false;  // Empty (the window hid) or not the size asked for: no picture rather than a wrong one.
                  }
                }
                if (--work->remaining > 0) return;
                FinishCapture(work);
              },
              job, item.stored, lists.scale));
      // DIP, as it is: cc applies the device scale itself (space_picture_policy.h).
      request->set_area(ToGfxRect(item.plan.request_area));
      request->set_result_task_runner(base::SequencedTaskRunner::GetCurrentDefault());
      item.contents->layer()->RequestCopyOfOutput(std::move(request));
    }
    return job;
  }

  // The bottom of the Favorites (and their empty card) in the pinned list.
  static int FavoritesBottom(views::View* contents) {
    int bottom = 0;
    std::function<void(views::View*, int)> visit = [&](views::View* view, int depth) {
      for (views::View* child : view->children()) {
        auto* tab = views::AsViewClass<TabView>(child);
        if ((tab && tab->IsCrescentFavorite()) || std::string_view(child->GetClassName()) == "FavoritesHint") {
          if (child->GetVisible())
            bottom = std::max(bottom, views::View::ConvertRectToTarget(view, contents, child->bounds()).bottom());
        } else if (depth < 2 && !tab) {
          visit(child, depth + 1);
        }
      }
    };
    visit(contents, 0);
    return bottom;
  }

  // Where the neighbour's picture shows in this window: each part from this window's own lists (a neighbour with fewer
  // Favorites rows must not cover this window's), clipped to them. None when the picture was taken at another sidebar
  // width or scale: the pager then slides the new content in instead of showing a wrong picture.
  struct Placement {
    std::vector<SpacePictureView::Placed> parts;  // In the sidebar's coordinates until offset by `area`.
    gfx::Rect area;  // The parts together.
    gfx::Rect clip;  // This window's lists.
  };
  std::optional<Placement> Place(const SpacePicture& picture) {
    auto* sidebar = Sidebar();
    const Lists lists = CurrentLists();
    if (!sidebar || !lists.valid || !PictureFitsSidebar(picture.sidebar_width, picture.scale, sidebar->width(), lists.scale))
      return std::nullopt;
    Placement placement;
    placement.clip = lists.box;
    std::vector<std::pair<gfx::ImageSkia, gfx::Rect>> placed;
    for (const auto& part : picture.parts) {
      const PictureRect here = PlacePicturePart(ToPictureRect(part.bounds), lists.top);
      const gfx::ImageSkiaRep& rep = part.image.GetRepresentation(picture.scale);
      const PictureRect drawn = PictureDrawRect(here.x, here.y, rep.pixel_width(), rep.pixel_height(), picture.scale);
      if (!ClipPicturePart(drawn, ToPictureRect(lists.box))) continue;  // Wholly outside this window's lists.
      placed.emplace_back(part.image, ToGfxRect(drawn));
      placement.area.Union(ToGfxRect(drawn));
    }
    if (placed.empty()) return std::nullopt;
    for (const auto& [image, rect] : placed)
      placement.parts.push_back({image, rect.origin() - placement.area.OffsetFromOrigin()});
    return placement;
  }

  // Shows the neighbouring Space's picture beside the content at `offset`
  // (none if it hasn't been seen yet, or doesn't fit this window).
  void ShowNeighbour(double offset) {
    auto* sidebar = Sidebar();
    if (!sidebar) return;
    const int direction = offset > 0 ? -1 : offset < 0 ? 1 : 0;
    auto* clip = clip_.view();
    if (direction && neighbour_ != direction && unplaced_ != direction) {
      // A new neighbour: place its picture (once; moving it afterwards is only a layer transform).
      const SpacePicture* picture = nullptr;
      const auto it = SpacePictures().find(direction < 0 ? previous_key_ : next_key_);
      if (it != SpacePictures().end() && !it->second.parts.empty()) picture = &it->second;
      std::optional<Placement> placement = picture ? Place(*picture) : std::nullopt;
      if (!placement) {
        if (clip) clip->SetVisible(false);
        neighbour_ = 0;
        unplaced_ = direction;  // Not tried again on every event of this swipe.
        return;
      }
      if (!clip) {
        auto view = std::make_unique<views::View>();
        view->SetPaintToLayer();
        view->layer()->SetFillsBoundsOpaquely(false);
        view->layer()->SetMasksToBounds(true);
        view->SetCanProcessEventsWithinSubtree(false);
        view->SetProperty(views::kViewIgnoredByLayoutKey, true);
        clip = sidebar->AddChildView(std::move(view));
        clip_.SetView(clip);
        picture_.SetView(clip->AddChildView(std::make_unique<SpacePictureView>()));
      }
      auto* painter = static_cast<SpacePictureView*>(picture_.view());
      painter->SetParts(std::move(placement->parts));
      // The clip is this window's lists, below the Favorites; the picture inside it is placed from the clip's corner.
      clip->SetBoundsRect(placement->clip);
      painter->SetBoundsRect(gfx::Rect(placement->area.origin() - placement->clip.OffsetFromOrigin(), placement->area.size()));
      clip->SetVisible(true);
      neighbour_ = direction;
    }
    // A swipe turned back into a direction whose picture didn't fit: the other direction's picture must not be moved
    // over to this side.
    if (direction && direction == unplaced_) {
      HideNeighbour();
      return;
    }
    if (!direction || !neighbour_ || !clip || !picture_.view()) {
      if (!direction && clip) clip->SetVisible(false);
      if (!direction) neighbour_ = 0;
      return;
    }
    auto* painter = static_cast<SpacePictureView*>(picture_.view());
    gfx::Transform transform;
    transform.Translate(static_cast<float>(offset + (direction < 0 ? -width_ : width_)), 0);
    painter->layer()->SetTransform(transform);
  }

  void HideNeighbour() {
    if (auto* clip = clip_.view()) clip->SetVisible(false);
    neighbour_ = 0;
  }

  void WheelEnded() {
    Release();
    fired_ = false;
  }

  void Release() {
    idle_.Stop();
    if (!tracking_) return;
    tracking_ = false;
    fired_ = true;
    if (gfx::Animation::PrefersReducedMotion()) return;
    const int target = SpacePagerTarget(offset_, velocity_, width_, has_previous_, has_next_);
    if (!target) stepped_to_ = window_;  // They settle back here.
    // Content moving right reveals the previous Space, so it leaves to the
    // right; spring back otherwise.
    // A switch is one page on Arc's curve: half to slide the old content out,
    // half to bring the new one in.
    const double to = target == 0 ? 0 : (target < 0 ? width_ : -width_);
    const base::TimeDelta duration = SpacePagerDuration(offset_, to, width_);
    Animate(offset_, to, target, target ? duration / 2 : duration);
  }

  void Animate(double from, double to, int direction, base::TimeDelta duration) {
    from_ = from;
    to_ = to;
    direction_ = direction;
    animation_.Stop();
    if (duration.is_zero() || from == to) {
      AnimationEnded(&animation_);
      return;
    }
    animation_.SetDuration(duration);
    animation_.Start();
  }

  // The swipe commits to the Space it previewed when it began, if the row still
  // has it; if the row changed meanwhile (a drag, a sync) and it is gone, the
  // swipe cancels and nothing switches.
  void Step(int direction, base::OnceClosure done = base::OnceClosure()) {
    stepped_to_.reset();
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<SwipeHandler> pager, std::optional<Stop> previewed, base::OnceClosure done) {
                         TraceSwitch("step-task");
                         if (!pager) return;
                         auto window = pager->window_;
                         if (window && previewed) {
                           const auto stops = Stops();
                           const bool there = std::ranges::find(stops, *previewed) != stops.end();
                           const bool here = CurrentStop(window.get(), stops) >= 0 &&
                                             stops[CurrentStop(window.get(), stops)] == *previewed;
                           // `done` runs when the switch is over: for another Profile's window, once this one is hidden
                           // (its old lists must not show again before that).
                           if (there && !here) {
                             HandOffToProfileThen(window.get(), previewed->profile, previewed->space, base::BindOnce([](base::WeakPtr<SwipeHandler> pager, BrowserWindowInterface* target) {
                               if (pager && target) pager->stepped_to_ = target->GetWeakPtr();
                             }, pager), std::move(done));
                             return;
                           }
                         }
                         if (done) std::move(done).Run();
                       },
                       weak_.GetWeakPtr(), direction < 0 ? previous_stop_ : next_stop_, std::move(done)));
  }

  // The lists stand still: a wheel's tick that came meanwhile has its turn, in the window the step went to. A step that went nowhere (its window closed, the switch was dropped) takes the tick with it, and so
  // does another Profile's window that is not the one the person is in now.
  void Settled() {
    stepping_since_ = base::TimeTicks();
#if BUILDFLAG(IS_WIN)
    const int queued = std::exchange(queued_step_, 0);
    if (!queued) return;
    // Asked as the tick is stepped: the person may go to a third window until then.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([](Window from, Window target, int direction) {
      if (!target || !target->GetWindow()->IsVisible() || (target.get() != from.get() && !target->GetWindow()->IsActive())) return;
      if (SwipeHandler* const shown = ForWindow(target.get())) shown->StepOnce(direction);
    }, window_, stepped_to_, queued));
#endif
  }

  // The switch happened (in this window, or another Profile's took over).
  void Arrived() {
    Shift(0);
    // A window another Profile's took over from is hidden: nothing to remember or show.
    if (window_ && window_->GetWindow()->IsVisible()) Capture();
    Settled();
  }
  void SlideIn(int direction) {
    if (!window_ || !window_->GetWindow()->IsVisible()) {
      Shift(0);
      Settled();
      return;
    }
    stepping_since_ = base::TimeTicks();
    // Nothing beside the new content: the old Space has gone.
    incoming_ = true;
    Animate(direction > 0 ? width_ : -width_, 0, 0, SpacePagerMetrics().page / 2);
  }

  // Moves the Space's content sideways (left to right layouts; a right to left
  // ScrollView uses its own transforms).
  TabStripView* Strip() {
    auto* strip = views::AsViewClass<TabStripView>(strip_.view());
    if (strip) return strip;
    std::function<TabStripView*(views::View*)> find = [&](views::View* v) -> TabStripView* {
      if (auto* found = views::AsViewClass<TabStripView>(v)) return found;
      for (views::View* child : v->children())
        if (auto* found = find(child)) return found;
      return nullptr;
    };
    strip = Sidebar() ? find(Sidebar()) : nullptr;
    strip_.SetView(strip);
    return strip;
  }

  void Shift(double offset) {
    // At rest nothing is shown beside the content, whatever else stops this early (a window or strip that is gone must
    // not leave a neighbour's picture visible).
    if (offset == 0) HideNeighbour();
    if (!window_ || base::i18n::IsRTL()) return;
    auto* strip = Strip();
    if (!strip) return;
    gfx::Transform transform;
    transform.Translate(static_cast<float>(offset), 0);
    for (views::ScrollView* scroll : {strip->pinned_tabs_scroll_view(), strip->unpinned_tabs_scroll_view()})
      if (scroll && scroll->contents() && scroll->contents()->layer())
        scroll->contents()->layer()->SetTransform(transform);
    if (click_offset_) {
      click_offset_ = offset;
#if !defined(OFFICIAL_BUILD)
      // Local QA samples the applied Today transform. No titles, IDs or URLs.
      static const bool trace = base::CommandLine::ForCurrentProcess()->HasSwitch("crescent-trace-space-slide");
      auto* today = strip->unpinned_tabs_scroll_view();
      if (trace && today && today->contents() && today->contents()->layer())
        LOG(INFO) << "CrescentSpaceSlide " << base::TimeTicks::Now().since_origin().InMicroseconds()
                  << " " << today->contents()->layer()->transform().To2dTranslation().x();
#endif
    }
    HoldFavorites(strip->pinned_tabs_scroll_view(), offset);
    if (offset == 0 || incoming_) {
      HideNeighbour();
      BlendSidebarBackdrop(window_.get(), nullptr, 0);
      return;
    }
    ShowNeighbour(offset);
    // The backdrop turns toward the neighbour's colours as far as it shows.
    const auto& look = offset > 0 ? previous_look_ : next_look_;
    BlendSidebarBackdrop(window_.get(), look ? &*look : nullptr, std::abs(offset) / std::max(width_, 1));
  }

  // `original` at the height `layer` is moved to now: the header kept on top of the list (crescent/sidebar_sticky_header.h) moves the Favorites up and down by
  // the same transform, and may do so during a swipe (rows that go leave less to scroll). The swipe only moves them sideways.
  static gfx::Transform AsLowAsNow(gfx::Transform original, const ui::Layer* layer) {
    const gfx::Transform now = layer->transform();
    if (now.IsIdentityOr2dTranslation() && original.IsIdentityOr2dTranslation())
      original.PostTranslate(0, now.To2dTranslation().y() - original.To2dTranslation().y());
    return original;
  }

  // Favorites belong to every Space, so they stay where they are while the
  // Space's content slides: each gets a layer, moved back by the offset, for
  // as long as the content is away.
  void HoldFavorites(views::ScrollView* pinned, double offset) {
    if (offset == 0) {
      for (auto& held : held_) {
        if (auto* view = held.view->view(); view && view->layer()) {
          if (view->layer() != held.layer.get()) continue;
          if (held.original) view->layer()->SetTransform(AsLowAsNow(*held.original, view->layer()));
          else view->DestroyLayer();
        }
      }
      // The header kept on top paints a copy of the sidebar's backdrop: one painted on the way is of another place.
      if (!held_.empty()) RepaintSidebarWashCopies();
      held_.clear();
      return;
    }
    if (!pinned || !pinned->contents()) return;
    std::function<void(views::View*, int)> visit = [&](views::View* view, int depth) {
      for (views::View* child : view->children()) {
        auto* tab = views::AsViewClass<TabView>(child);
        const bool favorite = (tab && tab->IsCrescentFavorite()) ||
                              std::string_view(child->GetClassName()) == "FavoritesHint";
        if (!favorite) {
          if (depth < 2 && !tab) visit(child, depth + 1);
          continue;
        }
        auto held = std::ranges::find_if(held_, [&](const auto& item) {
          return item.view->view() == child;
        });
        if (held == held_.end()) {
          std::optional<gfx::Transform> original;
          if (child->layer()) {
            original = child->layer()->transform();
          } else {
            child->SetPaintToLayer();
            child->layer()->SetFillsBoundsOpaquely(false);
          }
          held_.push_back({std::make_unique<views::ViewTracker>(child),
                           original, child->layer()->AsWeakPtr()});
          held = std::prev(held_.end());
        } else if (!child->layer()) {
          // The Favorite dropped its layer while the swipe went on (a tab view destroys its own layer when an
          // animation of its ends): it gets one again, and goes back to no layer when the swipe ends. Found as
          // a crash on a real Mac (2026-12-08): SetTransform on the layer that was gone.
          child->SetPaintToLayer();
          child->layer()->SetFillsBoundsOpaquely(false);
          held->original.reset();
          held->layer = child->layer()->AsWeakPtr();
        } else if (child->layer() != held->layer.get()) {
          // The view made a new layer of its own meanwhile: it is moved from its own transform, put back to it
          // when the swipe ends, and never destroyed by the pager.
          held->original = child->layer()->transform();
          held->layer = child->layer()->AsWeakPtr();
        }
        gfx::Transform back = AsLowAsNow(held->original.value_or(gfx::Transform()), child->layer());
        back.PostTranslate(static_cast<float>(-offset), 0);
        child->layer()->SetTransform(back);
      }
    };
    visit(pinned->contents(), 0);
  }

  Window window_;
  std::shared_ptr<SpaceIconSelection> pending_icon_;
  std::optional<double> click_offset_;
  std::string click_space_;
  bool tracking_ = false;
  bool fired_ = false;  // This gesture is done; its momentum is ignored.
  int width_ = 0;
  bool has_previous_ = false, has_next_ = false;
  double travel_ = 0, offset_ = 0, velocity_ = 0;
  int samples_ = 0;
  base::TimeTicks last_time_;
  base::TimeTicks stepping_since_;  // From the end of a slide out until the new Space's lists stand or slide in.
#if BUILDFLAG(IS_WIN)
  int queued_step_ = 0;             // A wheel's tick that came meanwhile.
#endif
  int queued_for_testing_ = 0;
  Window stepped_to_;  // The window the last step went to (this one, or another Profile's).
  double from_ = 0, to_ = 0;
  int direction_ = 0;  // Where the running slide goes on to; 0 to stay.
  gfx::CubicBezier curve_{kSpacePagerCurve[0], kSpacePagerCurve[1], kSpacePagerCurve[2], kSpacePagerCurve[3]};
  gfx::LinearAnimation animation_{this};
  base::OneShotTimer idle_;
  views::ViewTracker strip_;  // The sidebar's TabStripView, found once.
  struct HeldFavorite {
    std::unique_ptr<views::ViewTracker> view;
    std::optional<gfx::Transform> original;  // Empty if the pager created the layer.
    // Expires when the layer is destroyed, even if its replacement reuses the address.
    base::WeakPtr<ui::Layer> layer;
  };
  std::vector<HeldFavorite> held_;
  views::ViewTracker clip_;     // Clips the neighbour's picture to the lists.
  views::ViewTracker picture_;  // The neighbour's picture (a SpacePictureView).
  std::shared_ptr<CaptureJob> job_;  // The picture being taken.
  int neighbour_ = 0;           // Which neighbour it shows: -1, +1 or none.
  int unplaced_ = 0;            // A neighbour whose picture didn't fit this window, this swipe.
  std::string previous_key_, next_key_;  // The neighbours' pictures, found when a swipe begins.
  std::optional<Stop> previous_stop_, next_stop_;  // And the Spaces they show.
  std::optional<ThemeTokens> previous_look_, next_look_;  // And their looks.
  bool incoming_ = false;  // The new Space's content is sliding in.
  base::WeakPtrFactory<SwipeHandler> weak_{this};
};

class SidebarSwipe : public views::View, public views::ViewObserver {
  METADATA_HEADER(SidebarSwipe, views::View)

 public:
  explicit SidebarSwipe(BrowserWindowInterface* browser) : handler_(browser) {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetCanProcessEventsWithinSubtree(false);
    SetFocusBehavior(FocusBehavior::NEVER);
  }
  ~SidebarSwipe() override {
    Detach();
  }

  SwipeHandler* handler() { return &handler_; }

  void OnViewBoundsChanged(views::View*) override { handler_.CancelIconSlide(); }

  void ViewHierarchyChanged(const views::ViewHierarchyChangedDetails& details) override {
    // On Windows a change of theme takes the window's whole view tree out and puts it back. Every view then hears that it was
    // removed (`parent` is the tree's), but not that it was added again: this view never left the sidebar.
    if (details.child != this || (!details.is_add && details.parent != host_)) return;
    Detach();
    host_ = details.is_add ? details.parent.get() : nullptr;
    if (host_) {
      host_->AddPreTargetHandler(&handler_);
      host_->AddObserver(this);
    }
  }

 private:
  void Detach() {
    if (!host_) return;
    host_->RemovePreTargetHandler(&handler_);
    host_->RemoveObserver(this);
    host_ = nullptr;
  }

  SwipeHandler handler_;
  raw_ptr<views::View> host_ = nullptr;
};

BEGIN_METADATA(SidebarSwipe)
END_METADATA

// Gives back what is safe to give back and never waits, so it never answers busy. Two limits, accepted: a swipe running
// during a release may find no picture for a direction until the gesture ends (the content still slides, only the
// preview picture is missing); and a picture that finishes after a release fills the map again until the next signal.
bool ReleaseSpacePictures() {
  // A clip that is drawing keeps its own references to its images, so emptying the map blanks nothing on screen.
  SpacePictures().clear();
  for (SwipeHandler* handler : LiveSwipeHandlers()) handler->DropPictureView();
  return true;
}

SwipeHandler* SwipeHandler::ForWindow(BrowserWindowInterface* window) {
  auto* view = BrowserView::GetBrowserViewForBrowser(window);
  if (view && view->crescent_sidebar()) {
    for (views::View* child : view->crescent_sidebar()->children())
      if (auto* swipe = views::AsViewClass<SidebarSwipe>(child)) return swipe->handler();
  }
  return nullptr;
}

void CaptureBeforeHide(BrowserWindowInterface* source, std::shared_ptr<SwitchTrace> trace, base::OnceClosure done) {
  auto* pager = SwipeHandler::ForWindow(source);
  if (!pager) {
    std::move(done).Run();
    return;
  }
  // Run once by whichever comes first: the picture, or a short time out (a window being hidden may not get a frame).
  auto once = std::make_shared<base::OnceClosure>(std::move(done));
  auto run = [](std::shared_ptr<base::OnceClosure> pending) {
    if (*pending) std::move(*pending).Run();
  };
  // The time out is armed before the capture's own work (its signature hashes every tab's title and walks the rows'
  // geometry), so the wait counts from the start of that work, not from its end. On the time out the hand-off moves on and
  // the picture is given up on: a hidden window may never get its frame, and a picture nobody waits for must not keep its
  // bitmaps. The give-up is filled in below, before the posted task can run on this thread.
  auto give_up = std::make_shared<base::OnceClosure>();
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(
          [](std::shared_ptr<base::OnceClosure> pending, std::shared_ptr<base::OnceClosure> abandon) {
            if (*pending) std::move(*pending).Run();
            if (*abandon) std::move(*abandon).Run();
          },
          once, give_up),
      base::Milliseconds(kHidePictureWaitMs));
  TraceSwitch("capture-start", trace.get());
  // "capture-requested" is when the capture's own work on this thread ended: the signature and the rows' walk. A picture that
  // is still fresh (or none to take) runs `done` inline, from inside TakePicture, and that continuation shows the target and
  // applies the Space: the end is recorded before it runs, not after, or its time would be counted as the capture's.
  auto requested = std::make_shared<bool>(false);
  auto note_requested = [](std::shared_ptr<bool> requested, std::shared_ptr<SwitchTrace> trace) {
    if (*requested) return;
    *requested = true;
    TraceSwitch("capture-requested", trace.get());
  };
  *give_up = pager->TakePicture(base::BindOnce(
      [](decltype(note_requested) note, decltype(run) finish, std::shared_ptr<bool> requested, std::shared_ptr<SwitchTrace> trace,
         std::shared_ptr<base::OnceClosure> pending) {
        note(requested, trace);
        finish(std::move(pending));
      },
      note_requested, run, requested, trace, once));
  note_requested(requested, trace);
}

void HandOff(BrowserWindowInterface* from, const base::FilePath& profile, Selection select) {
  if (!IsHandOffWindow(from)) return;
  if (from->GetProfile()->GetPath() == profile) {
    std::move(select.apply).Run(from);
    return;
  }
  auto* manager = g_browser_process->profile_manager();
  if (!manager ||
      !manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile)) {
    return;
  }
  select.trace = std::make_shared<SwitchTrace>();
  if (auto* target = FindWindowFor(profile, from)) {
    TraceSwitch(target->GetWindow()->IsVisible() ? "window-visible" : "window-hidden", select.trace.get());
    TakeOver(from->GetWeakPtr(), std::move(select), target);
    return;
  }
  // The Profile has no window yet: it is loaded (when it is not), a window is made and its tabs restored. All of that is
  // done now, at the click. (Nothing makes or restores a Profile's window ahead of time: a window the person closed stays closed.)
  TraceSwitch(manager->GetProfileByPath(profile) ? "no-window-loaded" : "no-window-unloaded", select.trace.get());
  profiles::LoadProfileAsync(
      profile, base::BindOnce(
                   [](Window from, Selection select, Profile* profile) {
                     TraceSwitch("profile-loaded", select.trace.get());
                     if (!profile || select.superseded()) return;
                     profiles::OpenBrowserWindowForProfile(
                         base::BindOnce(
                             [](Window source, Selection chosen, BrowserWindowInterface* opened) {
                               TraceSwitch("window-opened", chosen.trace.get());
                               TakeOver(source, std::move(chosen), opened);
                             },
                             from, std::move(select)),
                         /*always_create=*/false, /*is_new_profile=*/false,
                         /*open_command_line_urls=*/false, profile);
                   },
                   from->GetWeakPtr(), std::move(select)));
}

}  // namespace

namespace {
void HandOffToProfileThen(BrowserWindowInterface* from, const base::FilePath& profile, const std::string& space_id,
                          SelectCallback done, base::OnceClosure settled) {
  // Runs the closure even when the switch is dropped before it starts.
  base::ScopedClosureRunner settle(std::move(settled));
  if (!IsHandOffWindow(from)) return;
  if (auto* pager = SwipeHandler::ForWindow(from)) pager->SupersedeIconSelection();
  HandOff(from, profile, {base::BindOnce([](std::string space, SelectCallback done,
                                           BrowserWindowInterface* target) {
    // Never into a Space that is still being made: it shows as an ordinary empty Space, with no Create a Space panel.
    Window target_weak = target->GetWeakPtr();
    if (!space.empty() && !IsDraftSpaceId(target->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref), space)) SwitchSpace(target, space);
    if (done && target_weak) std::move(done).Run(target);
  }, space_id, std::move(done)), {}, std::move(settle)});
}
}  // namespace

#if BUILDFLAG(IS_WIN)
void ShowBehindFrontWindow(BrowserWindowInterface* browser) {
  views::Widget* front = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (other != browser && other->GetWindow()->IsVisible() && !other->GetWindow()->IsMinimized()) front = WidgetOf(other);
    return !front;
  });
  views::Widget* const own = WidgetOf(browser);
  if (!own) {
    browser->GetWindow()->ShowInactive();
    return;
  }
  SetWindowCloaked(own->GetNativeWindow(), true);  // (it would be on top for a frame)
  browser->GetWindow()->ShowInactive();
  StackWindowBehind(own->GetNativeWindow(), front ? front->GetNativeWindow() : gfx::NativeWindow());
  SetWindowCloaked(own->GetNativeWindow(), false);
}
#endif

SpaceSlideState SpaceSlideStateForTesting(BrowserWindowInterface* window) {
  auto* pager = SwipeHandler::ForWindow(window);
  return pager ? pager->StateForTesting() : SpaceSlideState();
}

void HandOffToProfile(BrowserWindowInterface* from, const base::FilePath& profile,
                      const std::string& space_id, SelectCallback done) {
  HandOffToProfileThen(from, profile, space_id, std::move(done), base::OnceClosure());
}

void HandOffToProfileSettled(BrowserWindowInterface* from, const base::FilePath& profile, const std::string& space_id,
                             SelectCallback done, base::OnceClosure settled) {
  HandOffToProfileThen(from, profile, space_id, std::move(done), std::move(settled));
}

void SelectSpaceFromIcon(BrowserWindowInterface* from, const base::FilePath& profile,
                         const std::string& space_id) {
  if (auto* pager = SwipeHandler::ForWindow(from)) {
    HandOff(from, profile, pager->IconSelection(profile, space_id));
  } else {
    HandOffToProfile(from, profile, space_id);
  }
}

void CancelSpaceIconSlide(BrowserWindowInterface* window) {
  if (auto* pager = SwipeHandler::ForWindow(window)) pager->CancelIconSlide();
}

bool RunAfterSwitchPresented(BrowserWindowInterface* window, base::OnceClosure task) {
  if (!window) return false;
  for (SwitchTrace* trace : SwitchTrace::Live()) {
    if (trace->target == window->GetSessionID()) {
      trace->after.push_back(std::move(task));
      return true;
    }
  }
  return false;
}

bool IsHiddenByHandOff(BrowserWindowInterface* browser) {
  return browser && HiddenWindows().contains(browser->GetSessionID()) && !browser->GetWindow()->IsVisible();
}

#if !BUILDFLAG(IS_MAC)
bool OnlyHiddenWindowsWouldBeLeft(BrowserWindowInterface* closing) {
  // (a window that is off the screen is hidden, or closed already and called back once its pages have ended)
  if (browser_shutdown::IsTryingToQuit() || BrowserCloseManager::IsClosingWindows() || !closing->GetWindow()->IsVisible()) return false;
  bool hidden = false;
  for (auto* other : GetAllBrowserWindowInterfaces()) {
    if (other == closing || (!other->GetWindow()->IsVisible() && other->GetTabStripModel()->closing_all())) continue;
    if (!IsHiddenByHandOff(other)) return false;
    hidden = true;
  }
  return hidden;
}

// A popup is closed by its page, by an extension's sign-in that is done, or by hand, and quits nothing.
static bool IsPopup(BrowserWindowInterface* window) { return window->GetType() != BrowserWindowInterface::TYPE_NORMAL && !IsQuickWindow(window); }

void BringWindowBackFor(BrowserWindowInterface* closing) {
  if (!IsPopup(closing) || !OnlyHiddenWindowsWouldBeLeft(closing)) return;
  BrowserWindowInterface* back = nullptr;
  bool same = false;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (!IsHiddenByHandOff(other)) return true;
    same = other->GetProfile() == closing->GetProfile()->GetOriginalProfile();
    if (same || !back) back = other;
    return !same;
  });
  ShowHandedOffWindow(back);
}

bool QuitsInsteadOfClosing(BrowserWindowInterface* closing) {
  static bool asked = false;  // the quit is a task that has not run yet
  if (!OnlyHiddenWindowsWouldBeLeft(closing)) return false;
  if (IsPopup(closing) && !BrowserCloseManager::IsWaitingForAnswer()) return false;  // BringWindowBackFor, once its page lets it go
  if (asked || BrowserCloseManager::IsWaitingForAnswer()) return true;  // one quit: it may be waiting for the answer about a page or a download
  asked = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window) {
    asked = false;
    if (!window || browser_shutdown::IsTryingToQuit() || BrowserCloseManager::IsWaitingForAnswer()) return;  // Exit or Restart came first: this window goes, or stays, with its answer
    if (!OnlyHiddenWindowsWouldBeLeft(window.get())) {  // another window came up meanwhile: this one is only closed
      window->GetWindow()->Close();
      return;
    }
    if (IsHandOffWindow(window.get())) RememberFront(window.get());
    chrome::AttemptUserExit();
  }, closing->GetWeakPtr()));
  return true;
}
#endif

namespace {

// A window of the Profile that was in front when the browser last ran, on screen and not one this feature hid.
BrowserWindowInterface* FindFrontProfileWindow(const std::string& front, BrowserWindowInterface* exclude) {
  for (auto* other : GetAllBrowserWindowInterfaces()) {
    if (other != exclude && IsHandOffWindow(other) && ProfileDirectoryName(other) == front &&
        other->GetWindow()->IsVisible() && !IsHiddenByHandOff(other)) {
      return other;
    }
  }
  return nullptr;
}

// After a restore has shown its windows: hide `window` again once another
// normal window is on screen (other Profiles' windows may still be restoring,
// so look again for a few seconds). Without another window it stays shown, so
// a restart never ends with no window.
void HideRestoredWindow(Window window, int attempts_left) {
  if (!window || !window->GetWindow()->IsVisible()) return;
  // The Profile in front last time keeps its window on screen, whatever mark an older session file left on it (marks are
  // only written out every few seconds, and a swap since may have put this window in front).
  if (!MayHideMarkedWindow(FrontProfileName().has_value(), FrontProfileName() && ProfileDirectoryName(window.get()) == *FrontProfileName())) {
    MarkHidden(window.get(), false);
    return;
  }
  BrowserWindowInterface* shown = nullptr;
  // The Profile in front last time, when known: one visible window, not whichever restored first.
  if (FrontProfileName()) shown = FindFrontProfileWindow(*FrontProfileName(), window.get());
  if (!shown) {
    for (auto* other : GetAllBrowserWindowInterfaces()) {
      if (other != window.get() && IsHandOffWindow(other) && other->GetWindow()->IsVisible() &&
          !IsHiddenByHandOff(other)) {
        shown = other;
        break;
      }
    }
  }
  if (!shown) {
    if (attempts_left > 0) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&HideRestoredWindow, window, attempts_left - 1),
          base::Milliseconds(250));
    } else {
      MarkHidden(window.get(), false);
    }
    return;
  }
  HideWithoutAnimation(window.get());
  MarkHidden(window.get(), true);
  shown->GetWindow()->Activate();
}

// A window the session restore made after a CRASH, of another Profile than the one in front: hidden once the front
// Profile's window is up, so one window is on screen, not one a Profile (the crash lost the hidden marks). Without a
// recorded front Profile, or its window, they all stay (a restart never ends with no window).
void HideCrashRestoredWindow(Window window, int attempts_left) {
  if (!window || !IsHandOffWindow(window.get()) || !FrontProfileName()) return;
  if (!MayHideMarkedWindow(true, ProfileDirectoryName(window.get()) == *FrontProfileName())) return;
  if (FrontWindow().get() == window.get()) return;  // A hand-off made it the front window since.
  BrowserWindowInterface* shown = FindFrontProfileWindow(*FrontProfileName(), window.get());
  if (!shown || !window->GetWindow()->IsVisible()) {
    if (attempts_left > 0) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&HideCrashRestoredWindow, window, attempts_left - 1), base::Milliseconds(250));
    }
    return;
  }
  HideWithoutAnimation(window.get());
  MarkHidden(window.get(), true);
  shown->GetWindow()->Activate();
}

void ReadFrontProfile(base::OnceClosure then) {
  static bool loaded = false;
  const base::FilePath file = FrontProfilePath();
  if (loaded || file.empty()) {
    std::move(then).Run();  // Nothing to read: the caller goes on without a recorded front Profile.
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce([](base::FilePath path) {
        std::string name;
        if (!base::ReadFileToStringWithMaxSize(path, &name, 4096)) name.clear();
        return name;
      }, file),
      base::BindOnce(
          [](base::OnceClosure then, std::string name) {
            loaded = true;
            // A hand-off that already ran in this session is newer than the file.
            if (!name.empty() && !FrontProfileName()) FrontProfileName() = name;
            std::move(then).Run();
          },
          std::move(then)));
}

bool LastExitCrashed(BrowserWindowInterface* browser) {
  return ExitTypeService::GetLastSessionExitType(browser->GetProfile()->GetOriginalProfile()) == ExitType::kCrashed;
}

}  // namespace

void RestoreHandedOffWindow(BrowserWindowInterface* browser, const std::map<std::string, std::string>& data) {
  if (!IsHandOffWindow(browser)) return;
  ObserveActivations();
  const bool first_restore = ClaimFirstRestore(ProfileDirectoryName(browser));
  const bool opened_at_start = WasOpenedAtStart(browser->GetProfile()->GetPath().AsUTF8Unsafe());
  const auto found = data.find(kHandedOffWindowKey);
  const bool marked = found != data.end() && found->second == "1";
  if (marked) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    // While a Mac's first pull holds the browser's windows (first_pull_gate.h), BrowserView::Show keeps this one hidden from the start: it is marked, never shown and hidden again.
    if (FirstPullHoldsWindow(browser)) {
      MarkHidden(browser, true);
      return;
    }
#endif
    if (!opened_at_start) return;  // The person has just asked for this window.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&ReadFrontProfile, base::BindOnce(&HideRestoredWindow, browser->GetWeakPtr(), /*attempts_left=*/40)));
    return;
  }
  // Called for the windows a session restore makes, and only for them. After a crash the hidden marks may be missing,
  // so the ones of Profiles other than the front one are looked at once the front Profile is known (the decision is made
  // there, with the Profile's name: ShouldHideAfterCrash). After a normal quit nothing is hidden here.
  if (!LastExitCrashed(browser)) return;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&ReadFrontProfile,
                     base::BindOnce(
                         [](bool opened_at_start, bool first_restore, Window window) {
                           if (!window || !FrontProfileName()) return;
                           StartupWindowFacts facts;
                           facts.opened_at_start = opened_at_start;
                           facts.first_restore_of_profile = first_restore;
                           facts.restored_by_session = true;
                           facts.last_exit_crashed = true;
                           facts.front_known = true;
                           facts.is_front_profile = ProfileDirectoryName(window.get()) == *FrontProfileName();
                           if (ShouldHideAfterCrash(facts)) HideCrashRestoredWindow(window, /*attempts_left=*/60);
                         },
                         opened_at_start, first_restore, browser->GetWeakPtr())));
}

base::ScopedClosureRunner CrashedStart(Profile* profile) {
  if (ExitTypeService::GetLastSessionExitType(profile->GetOriginalProfile()) != ExitType::kCrashed) return {};
  // Before its window shows: that activation is not the person's. The first restore lasts until the launch is over, however
  // long that takes (reading a big session runs other tasks meanwhile).
  ObserveActivations();
  const std::string name = profile->GetPath().BaseName().AsUTF8Unsafe();
  if (SpentRestores().contains(name) || !OpenRestores().insert(name).second) return {};
  return base::ScopedClosureRunner(base::BindOnce([](base::FilePath path, std::string name) {
    for (auto* browser : GetAllBrowserWindowInterfaces()) {
      if (browser->GetProfile()->GetPath() == path) RestoreHandedOffWindow(browser, {});
    }
    EndFirstRestoreSoon(name);
  }, profile->GetPath(), name));
}

void HandOffToWindow(BrowserWindowInterface* from, BrowserWindowInterface* target, base::OnceClosure settled, base::OnceCallback<void(BrowserWindowInterface*)> apply) {
  base::ScopedClosureRunner settle(std::move(settled));  // (also when the switch is dropped before it starts)
  if (!IsHandOffWindow(from) || !IsHandOffWindow(target)) return;
  if (auto* pager = SwipeHandler::ForWindow(from)) pager->SupersedeIconSelection();
  Selection select;
  select.settled = std::move(settle);
  select.apply = std::move(apply);
  if (from != target) {
    select.trace = std::make_shared<SwitchTrace>();
    TraceSwitch(target->GetWindow()->IsVisible() ? "window-visible" : "window-hidden", select.trace.get());
  }
  TakeOver(from->GetWeakPtr(), std::move(select), target);
}

#if !BUILDFLAG(IS_MAC)
namespace {
// Once the quit is over: it was called off with "Stay". When the page that stays is in one of these windows (the question left it the active one), that window takes the place of the one in front, as
// with a switch to it. The others are hidden again.
void SettleAskingWindows() {
  std::vector<Window>& asking = AskingWindows();
  std::erase_if(asking, [](const Window& window) { return !window; });
  if (asking.empty()) return;  // (the browser is gone, or going)
  if (BrowserCloseManager::IsWaitingForAnswer() || BrowserCloseManager::IsClosingWindows() || browser_shutdown::IsTryingToQuit()) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&SettleAskingWindows), base::Milliseconds(200));
    return;
  }
  const std::vector<Window> settled = std::exchange(asking, {});
  BrowserWindowInterface* const front = FrontWindow().get();
  BrowserWindowInterface* last = GlobalBrowserCollection::GetInstance()->GetLastActiveBrowser();
  const bool asked = std::ranges::any_of(settled, [&](const Window& window) { return window.get() == last; });
  if (!asked) last = front && front->GetWindow()->IsVisible() ? nullptr : settled.back().get();  // (one window stays on screen)
  for (const Window& window : settled)
    if (window && window.get() != last) HideWithoutAnimation(window.get());
  if (!last) return;
  if (front && front != last && IsHandOffWindow(front) && IsHandOffWindow(last) && front->GetWindow()->IsVisible()) {
    HandOffToWindow(front, last);
    return;
  }
  RememberFront(last);
  MarkHidden(last, false);
}
}  // namespace
#endif

void ShowHandedOffWindow(BrowserWindowInterface* window) {
  if (!window) return;
#if !BUILDFLAG(IS_MAC)
  if (BrowserCloseManager::IsWaitingForAnswer() && IsHiddenByHandOff(window)) {
    std::vector<Window>& asking = AskingWindows();
    if (asking.empty()) base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&SettleAskingWindows), base::Milliseconds(200));
    asking.push_back(window->GetWeakPtr());
    ShowWithoutAnimation(window);
    return;
  }
#endif
  ShowWithoutAnimation(window);
  RememberFront(window);
  MarkHidden(window, false);
}

bool NeverShownWindowAllowed(Profile* profile) {
  // The factory below ends the process (a CHECK) when the browser may not make a window for the Profile now: during shutdown, with forced private browsing, under a policy that forbids browser windows, or
  // for a Profile that is being deleted. Ask first.
  return profile && profile->IsRegularProfile() && !IsProfileBeingDeleted(profile->GetPath()) && !browser_shutdown::IsTryingToQuit() && GetBrowserWindowCreationStatusForProfile(*profile) == BrowserWindowInterface::CreationStatus::kOk;
}

BrowserWindowInterface* CreateNeverShownWindow(Profile* profile) {
  if (!NeverShownWindowAllowed(profile)) return nullptr;
  // Created, never shown: nothing here calls Show(), so no window appears and the Profile can be read (phone_sync::CollectPublishSnapshot sees its tab strip). The factory is the one the browser
  // itself uses (Browser::Create is private); `from_user_gesture` is false because no person asked for this window.
  BrowserWindowInterface* browser = CreateBrowserWindow(BrowserWindowCreateParams(*profile, /*from_user_gesture=*/false));
  if (!browser) return nullptr;
  chrome::AddTabAt(browser, GURL(chrome::kChromeUINewTabURL), /*index=*/-1, /*foreground=*/true);
  MarkHidden(browser, true);  // a restart restores it hidden, as after a Space switch
  return browser;
}

bool HadAWindowOnDisk(const base::FilePath& path) {
  for (const char* folder : {"Sessions", "Sessions_Encrypted"}) {
    if (!base::FileEnumerator(path.AppendASCII(folder), /*recursive=*/false, base::FileEnumerator::FILES, FILE_PATH_LITERAL("Session_*")).Next().empty()) return true;
  }
  return false;
}

void GiveNeverShownWindow(const base::FilePath& path, base::OnceCallback<void(NeverShown)> done) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE}, base::BindOnce(&HadAWindowOnDisk, path),
      base::BindOnce(
          [](base::FilePath path, base::OnceCallback<void(NeverShown)> done, bool had) {
            auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
            if (had || !manager) {
              std::move(done).Run(had ? NeverShown::kNotNeeded : NeverShown::kFailed);
              return;
            }
            manager->LoadProfileByPath(path, /*incognito=*/false, base::BindOnce([](base::OnceCallback<void(NeverShown)> done, Profile* profile) {
              bool has = false;
              // (One whose last Space was deleted has none on purpose: a window would give it a new one.)
              const bool emptied = profile && profile->GetPrefs()->GetBoolean(kProfileSpacesRemovedPref) && profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).empty();
              if (profile) {
                ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
                  has = window->GetProfile() == profile && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled();
                  return !has;
                });
              }
              std::move(done).Run(has || emptied ? NeverShown::kNotNeeded : profile && !ProfileIsRestoring(profile) && CreateNeverShownWindow(profile) ? NeverShown::kMade : NeverShown::kFailed);
            }, std::move(done)));
          },
          path, std::move(done)));
}

void RevealPreparedWindow(BrowserWindowInterface* window) {
  ShowHandedOffWindow(window);
}

void KeepPreparedWindowHidden(BrowserWindowInterface* window) {
  if (window) MarkHidden(window, true);
}

// Next and Previous wrap from the last Space to the first when there are more
// than two (space_pager_policy.h).
bool CanStepSpace(BrowserWindowInterface* from, int direction) {
  if (!IsHandOffWindow(from)) return false;
  const auto stops = Stops();
  return NextSpaceStop(CurrentStop(from, stops), direction, static_cast<int>(stops.size())).has_value();
}

namespace {
void StepSpaceThen(BrowserWindowInterface* from, int direction, base::OnceClosure settled) {
  base::ScopedClosureRunner settle(std::move(settled));
  if (!CanStepSpace(from, direction)) return;
  const auto stops = Stops();
  const Stop& next = stops[*NextSpaceStop(CurrentStop(from, stops), direction, static_cast<int>(stops.size()))];
  HandOffToProfileThen(from, next.profile, next.space, SelectCallback(), settle.Release());
}
}  // namespace

void StepSpace(BrowserWindowInterface* from, int direction) { StepSpaceThen(from, direction, base::OnceClosure()); }

namespace {

// Getting the hidden windows ready (space_picture_policy.h: kPrepareFirstDelayMs). Only windows this feature itself hid
// (IsHiddenByHandOff), alive and not closing; only when the browser is truly idle (no input for kPrepareIdleMs, no session
// restore running anywhere, not quitting, the front window shown, not fullscreen, no switch under way); one window per idle
// slice. A hidden window's views were last laid out at its own size; the first switch to it gives it the front window's
// bounds and lays everything out at the click. This does that earlier, without showing anything and without loading, making
// or restoring anything: no window is ever made here. Each step logs how long it took.
struct PrepareState {
  std::set<std::string> done;
  int waits = 0;
  bool scheduled = false;
};
PrepareState& Prepare() {
  static base::NoDestructor<PrepareState> state;
  return *state;
}

// ui::CalculateIdleTime is whole seconds since the last input.
int64_t IdleMs(int seconds) { return int64_t{seconds} * 1000; }

// The window the person is in: the last active normal window if it shows, else the one a switch put in front.
BrowserWindowInterface* PersonsWindow() {
  auto* last = GlobalBrowserCollection::GetInstance()->GetLastActiveBrowser();
  if (IsHandOffWindow(last) && last->GetWindow()->IsVisible()) return last;
  auto* front = FrontWindow().get();
  return IsHandOffWindow(front) && front->GetWindow()->IsVisible() ? front : nullptr;
}

bool AnySessionRestoring(ProfileManager* manager) {
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (profile && SessionRestore::IsRestoring(profile)) return true;
  }
  return false;
}

void PrepareNext();
void SchedulePrepare(int delay_ms) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PrepareNext),
                                                                     base::Milliseconds(delay_ms));
}

// A hidden window of another Profile: its views are laid out at the size of the window in front now, not at the click.
void PrepareHiddenWindow(BrowserWindowInterface* hidden, BrowserWindowInterface* front) {
  views::Widget* widget = WidgetOf(hidden);
  if (!widget || widget->IsVisible() || widget->IsClosed()) return;
  auto* model = hidden->GetTabStripModel();
  if (!model || model->closing_all()) return;
  ui::BaseWindow* target = hidden->GetWindow();
  ui::BaseWindow* source = front->GetWindow();
  if (target->IsMinimized()) return;  // The person's own minimized window, not one this feature hid.
  WindowSwapFacts facts;
  facts.source_fullscreen = source->IsFullscreen();
  facts.target_fullscreen = target->IsFullscreen();
  const base::TimeTicks start = base::TimeTicks::Now();
  if (ShouldCopyBounds(facts) && MayPrepareBounds(IsMaximizedState(source), IsMaximizedState(target)) && target->GetBounds() != source->GetBounds()) {
    target->SetBounds(source->GetBounds());
  }
  const base::TimeTicks resized = base::TimeTicks::Now();
  widget->LayoutRootViewIfNecessary();
  LOG(INFO) << "CrescentSpaceSwitch prepared-layout resize=" << (resized - start).InMilliseconds()
            << "ms layout=" << (base::TimeTicks::Now() - resized).InMilliseconds() << "ms, tabs=" << model->count();
}

void PrepareNext() {
  PrepareState& state = Prepare();
  auto* manager = g_browser_process && !g_browser_process->IsShuttingDown() ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return;
  BrowserWindowInterface* front = PersonsWindow();
  PrepareFacts facts;
  facts.shutting_down = browser_shutdown::IsTryingToQuit();
  facts.front_visible = front != nullptr;
  if (front) {
    facts.front_minimized = front->GetWindow()->IsMinimized();
    facts.front_fullscreen = front->GetWindow()->IsFullscreen();
  }
  facts.app_active = front && CrescentIsActiveApp() && HoldsKey(front);
  facts.switch_running = SwitchInFlight();
  facts.restore_running = AnySessionRestoring(manager);
  facts.idle_ms = IdleMs(ui::CalculateIdleTime());
  if (facts.shutting_down) return;
  if (!MayPrepareNow(facts)) {
    if (++state.waits <= kPrepareMaxWaits) SchedulePrepare(kPrepareRetryMs);
    return;
  }
  state.waits = 0;
  std::vector<std::string> row;
  for (const Stop& stop : Stops()) row.push_back(stop.profile.BaseName().AsUTF8Unsafe());
  const auto next = NextProfileToPrepare(row, ProfileDirectoryName(front), state.done);
  if (!next) return;  // Every Profile of the row has been looked at.
  state.done.insert(*next);
  // One window: the Profile's hidden one, if this feature hid it (a window the person has open, or none, is left alone).
  for (auto* browser : GetAllBrowserWindowInterfaces()) {
    if (browser != front && IsHandOffWindow(browser) && ProfileDirectoryName(browser) == *next && IsHiddenByHandOff(browser)) {
      PrepareHiddenWindow(browser, front);
      break;
    }
  }
  SchedulePrepare(kPrepareGapMs);
}

}  // namespace

std::unique_ptr<views::View> CreateSidebarSwipe(BrowserWindowInterface* browser) {
  ObserveActivations();  // Every window passes here, before the person can show another Profile's.
  // Once, from the first window: the other Profiles get ready when the browser has been quiet for a while
  // (--crescent-no-prepare-profiles leaves it to the click, for tests that count windows).
  if (PrepareState& state = Prepare(); !state.scheduled) {
    state.scheduled = true;
    if (!base::CommandLine::ForCurrentProcess()->HasSwitch("crescent-no-prepare-profiles")) SchedulePrepare(kPrepareFirstDelayMs);
  }
  return std::make_unique<SidebarSwipe>(browser);
}

}  // namespace crescent
