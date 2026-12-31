// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/residency.h"

#include <algorithm>

#include "chrome/browser/media/webrtc/media_capture_devices_dispatcher.h"
#include "chrome/browser/media/webrtc/media_stream_capture_indicator.h"
#include "chrome/browser/picture_in_picture/picture_in_picture_window_manager.h"
#include "chrome/browser/resource_coordinator/lifecycle_unit_state.mojom.h"
#include "chrome/browser/resource_coordinator/tab_lifecycle_unit_external.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/recently_audible_helper.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/performance_manager/freezing/freezing_policy.h"
#include "components/performance_manager/public/graph/frame_node.h"
#include "components/performance_manager/public/graph/page_node.h"
#include "components/performance_manager/public/performance_manager.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/keep_loaded.h"
#include "crescent/peek.h"
#include "crescent/tab_use_policy.h"
#include "third_party/blink/public/common/page_state/page_state.h"
#include "third_party/blink/public/common/page_state/page_state_serialization.h"
#include "third_party/blink/public/mojom/frame/sudden_termination_disabler_type.mojom-shared.h"
#include "third_party/blink/public/mojom/permissions/permission_status.mojom-shared.h"

namespace crescent {

bool HoldsDraft(content::WebContents* contents) {
  const content::NavigationEntry* entry = contents->GetController().GetLastCommittedEntry();
  const std::string encoded = entry ? entry->GetPageState().ToEncodedData() : std::string();
  if (encoded.empty()) return false;
  blink::ExplodedPageState state;
  if (!blink::DecodePageState(encoded, &state)) return true;
  std::vector<const blink::ExplodedFrameState*> frames{&state.top};
  for (size_t i = 0; i < frames.size(); ++i) {
    if (FormStateHasText(frames[i]->document_state)) return true;
    for (const blink::ExplodedFrameState& child : frames[i]->children) frames.push_back(&child);
  }
  return false;
}

bool PageMayAskBeforeLeaving(content::WebContents* contents) {
  if (!contents) return false;
  // A page can only ask before leaving from a frame that has a beforeunload
  // handler and has had a user gesture since it loaded (Blink blocks the
  // prompt otherwise). Many sites register a handler that can never ask, and
  // unload handlers never ask at all.
  //
  // A gesture counts for the frame it was in, the frames around it and every
  // frame of the same origin, but only the first two are recorded here. A
  // gesture anywhere in the page is always recorded for its main frame, so
  // that record stands for the frames that were missed.
  const auto had_gesture = [](content::RenderFrameHost* frame) {
    const auto node = performance_manager::PerformanceManager::GetFrameNodeForRenderFrameHost(frame);
    // Without the frame's record, assume it had one.
    return !node || node->HadUserActivation();
  };
  const bool page_had_gesture = had_gesture(contents->GetPrimaryMainFrame());
  bool may_ask = false;
  contents->GetPrimaryMainFrame()->ForEachRenderFrameHost([&](content::RenderFrameHost* frame) {
    may_ask = may_ask || (frame->GetSuddenTerminationDisablerState(
                              blink::mojom::SuddenTerminationDisablerType::kBeforeUnloadHandler) &&
                          (page_had_gesture || had_gesture(frame)));
  });
  return may_ask;
}

bool EditedByPerson(content::WebContents* contents) {
  const auto page = performance_manager::PerformanceManager::GetPrimaryPageNodeForWebContents(contents);
  return page && (page->HadFormInteraction() || page->HadUserEdits());
}

bool PageMayHaveTypedText(content::WebContents* page) { return EditedByPerson(page) || HoldsDraft(page); }

std::vector<content::WebContents*> PagesThatCloseWith(tabs::TabInterface* tab) {
  std::vector<content::WebContents*> out{tab->GetContents()};
  if (auto* peek = PeekPageOf(tab)) out.push_back(peek);
  if (auto* above = PictureInPictureWindowManager::GetInstance(); above->GetWebContents() == tab->GetContents() && above->GetChildWebContents()) out.push_back(above->GetChildWebContents());
  return out;
}

bool MayHaveTypedText(tabs::TabInterface* tab) { return std::ranges::any_of(PagesThatCloseWith(tab), &PageMayHaveTypedText); }

namespace {
// Whether the person allowed the page's site to send notifications, as Chromium keeps it for its own memory rules (it follows the setting while the page is open).
bool SiteMayNotify(content::WebContents* contents) {
  const auto page = performance_manager::PerformanceManager::GetPrimaryPageNodeForWebContents(contents);
  return page && page->GetNotificationPermissionStatus() == blink::mojom::PermissionStatus::GRANTED;
}
// Whether the page's row shows a speaker: it sounds, or did a moment ago (between two notes).
bool Sounds(content::WebContents* contents) {
  const RecentlyAudibleHelper* helper = RecentlyAudibleHelper::FromWebContents(contents);
  return contents->IsCurrentlyAudible() || (helper && helper->WasRecentlyAudible());
}
}  // namespace

ResidencyFacts TabResidencyFacts(tabs::TabInterface* tab) {
  ResidencyFacts facts;
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  if (!contents) {
    facts.loaded = false;
    return facts;
  }
  facts.loaded = !contents->WasDiscarded() && !contents->GetController().NeedsReload() &&
                 !(tab->IsPinned() && IsStashed(contents));
  facts.visible = tab->IsActivated() ||
                  contents->GetVisibility() == content::Visibility::VISIBLE;
  if (const auto split = tab->GetSplit(); split && tab->GetBrowserWindowInterface()) {
    auto* model = tab->GetBrowserWindowInterface()->GetTabStripModel();
    // A split view that is just being taken out of the strip (dragged into a window of its own) is not in it any more, and its pages still say which one they are in. This is asked then too: a page's
    // visibility changes in the middle of it. They are on their way somewhere, so they count as shown.
    if (!model->ContainsSplit(*split)) {
      facts.visible_split_pane = true;
    } else {
      for (auto* pane : model->GetSplitData(*split)->ListTabs()) facts.visible_split_pane |= pane->IsActivated();
    }
  }
  facts.playing_media = Sounds(contents);
  facts.picture_in_picture =
      contents->HasPictureInPictureVideo() || contents->HasPictureInPictureDocument();
  if (auto* dispatcher = MediaCaptureDevicesDispatcher::GetInstance()) {
    if (auto indicator = dispatcher->GetMediaStreamCaptureIndicator()) {
      facts.capturing = indicator->IsCapturingUserMedia(contents) ||
                        indicator->IsBeingMirrored(contents) ||
                        indicator->IsCapturingWindow(contents) ||
                        indicator->IsCapturingDisplay(contents);
    }
  }
  facts.edited = EditedByPerson(contents);
  facts.beforeunload = PageMayAskBeforeLeaving(contents);
  facts.kept_loaded = IsKeptLoaded(contents);
  facts.owns_peek = TabOwnsPeek(tab);
  facts.pin = tab->IsPinned() && !tab->IsSplit() && !SavedURL(contents).is_empty();
  facts.may_notify = tab->IsPinned() && SiteMayNotify(contents);
  return facts;
}

bool IsTabKeptLoaded(tabs::TabInterface* tab) {
  return tab && IsKeptLoaded(tab->GetContents());
}

void SetTabKeptLoaded(tabs::TabInterface* tab, bool kept) {
  if (!tab || !tab->GetContents()) return;
  SetKeepLoaded(tab->GetContents(), kept);
  // Freezing reads the flag when it decides; ask it to decide again now, so a
  // frozen page thaws as soon as the user keeps it loaded.
  if (!performance_manager::PerformanceManager::IsAvailable()) return;
  auto page = performance_manager::PerformanceManager::GetPrimaryPageNodeForWebContents(
      tab->GetContents());
  auto* freezing = performance_manager::PerformanceManager::GetGraph()
                       ->GetRegisteredObjectAs<performance_manager::FreezingPolicy>();
  if (page && freezing) freezing->UpdateFrozenStateForPage(page.get());
}

namespace {
// The facts for a pin that closes or is to be unloaded: with whether it holds typed text, which nothing else asks for (it takes reading the page's saved forms).
ResidencyFacts ClosingFacts(tabs::TabInterface* tab) {
  ResidencyFacts facts = TabResidencyFacts(tab);
  facts.typed_text = facts.loaded && tab->IsPinned() && MayHaveTypedText(tab);
  return facts;
}
}  // namespace

std::optional<UnloadBlock> TabUnloadBlock(tabs::TabInterface* tab) {
  return ManualUnloadBlock(ClosingFacts(tab));
}

bool TabInUse(tabs::TabInterface* tab) { return ProtectedRegardless(TabResidencyFacts(tab)).has_value(); }

bool MayUnloadOnItsOwn(content::WebContents* contents) {
  tabs::TabInterface* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  return !tab || !AutomaticUnloadBlock(TabResidencyFacts(tab));
}

namespace {
// A pin or a Favorite that is being closed: what was asked for, and what its page has answered.
class PinClosing : public content::WebContentsObserver, public content::WebContentsUserData<PinClosing> {
 public:
  enum class Step {
    kNone,
    kFromMenu,  // The person chose to unload the page: it may ask.
    kSilent,    // The Close Tab key: the page is asked and shows nothing.
    kAgreed,    // The page may go, and runs its unload handlers.
  };
  ~PinClosing() override = default;
  Step step = Step::kNone;
  bool to_saved_page = true;
  bool would_ask = false;  // It stayed loaded because it would have asked.

  // Off when the page, or the person, answers "stay" to a question that was shown.
  void BeforeUnloadFired(bool proceed) override {
    if (!proceed && step == Step::kFromMenu) step = Step::kNone;
  }
  void BeforeUnloadDialogCancelled() override {
    if (step == Step::kFromMenu) step = Step::kNone;
  }
  // Another document has answered nothing. (The old one's answer is dropped by content.)
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || !navigation->HasCommitted() || navigation->IsSameDocument()) return;
    step = Step::kNone;
    would_ask = false;
  }

 private:
  friend class content::WebContentsUserData<PinClosing>;
  explicit PinClosing(content::WebContents* contents)
      : content::WebContentsObserver(contents), content::WebContentsUserData<PinClosing>(*contents) {}
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(PinClosing);

PinClosing* ClosingOf(content::WebContents* contents) { return contents ? PinClosing::FromWebContents(contents) : nullptr; }
PinClosing& BeginClosing(content::WebContents* contents) {
  PinClosing::CreateForWebContents(contents);  // (nothing when it is there already)
  return *PinClosing::FromWebContents(contents);
}

int g_closes_from_menu = 0;
}  // namespace

ScopedCloseFromMenu::ScopedCloseFromMenu() { ++g_closes_from_menu; }
ScopedCloseFromMenu::~ScopedCloseFromMenu() { --g_closes_from_menu; }
bool ScopedCloseFromMenu::On() { return g_closes_from_menu > 0; }

bool UnloadAsked(content::WebContents* contents) {
  const PinClosing* closing = ClosingOf(contents);
  return closing && (closing->step == PinClosing::Step::kFromMenu || closing->step == PinClosing::Step::kAgreed);
}

bool UnloadsToSavedPage(content::WebContents* contents) {
  const PinClosing* closing = ClosingOf(contents);
  return !closing || closing->to_saved_page;
}

void UnloadAskedDone(content::WebContents* contents) {
  if (PinClosing* closing = ClosingOf(contents)) {
    closing->step = PinClosing::Step::kNone;
    closing->to_saved_page = true;
  }
}

void AskInSilence(content::WebContents* contents) {
  PinClosing& closing = BeginClosing(contents);
  closing.step = PinClosing::Step::kSilent;
  closing.would_ask = false;
}

bool AskedInSilence(content::WebContents* contents) {
  const PinClosing* closing = ClosingOf(contents);
  return closing && closing->step == PinClosing::Step::kSilent;
}

void NoteWouldAsk(content::WebContents* contents) { BeginClosing(contents).would_ask = true; }

bool SilentAnswerKeepsPage(content::WebContents* contents, bool proceed) {
  if (!AskedInSilence(contents)) return false;
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  const bool open_again = !tab || tab->IsActivated();
  UnloadAskedDone(contents);
  if (!proceed) {
    NoteWouldAsk(contents);
    if (!open_again) SetLeftOpen(contents, true);
    return false;
  }
  if (open_again) return true;
  ClosingOf(contents)->step = PinClosing::Step::kAgreed;
  return false;
}

std::optional<StayReason> TabStaysWhenClosed(tabs::TabInterface* tab) {
  return StaysWhenClosed(ClosingFacts(tab), /*would_ask=*/false);
}

std::optional<StayReason> TabStayReason(tabs::TabInterface* tab) {
  if (!tab || !tab->GetContents() || !tab->IsPinned()) return std::nullopt;
  const PinClosing* closing = ClosingOf(tab->GetContents());
  return StaysWhenClosed(ClosingFacts(tab), closing && closing->would_ask);
}

PinCloseNow HowPinCloses(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  if (UnloadAsked(contents)) return PinCloseNow::kUnload;
  if (ClosingPinUnloadsWhateverItDoes(tab->IsActivated(), IsKeptLoaded(contents), ClosingFacts(tab).typed_text)) {
    // (noted: a page that asks comes to the front to do so, and is still to go when the answer is yes)
    BeginClosing(contents).step = PinClosing::Step::kFromMenu;
    return PinCloseNow::kUnload;
  }
  return TabStaysWhenClosed(tab) ? PinCloseNow::kLeave : PinCloseNow::kLeaveAndAsk;
}

bool UnloadPin(tabs::TabInterface* tab, bool to_saved_page) {
  BrowserWindowInterface* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  TabStripModel* model = window ? window->GetTabStripModel() : nullptr;
  if (!model || model->GetIndexOfTab(tab) == TabStripModel::kNoTab || !TabResidencyFacts(tab).pin) return false;
  content::WebContents* contents = tab->GetContents();
  PinClosing& closing = BeginClosing(contents);
  closing.step = PinClosing::Step::kFromMenu;
  closing.to_saved_page = to_saved_page;
  model->CloseWebContents(contents, TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
  return true;
}

bool StaysLoaded(content::WebContents* contents) {
  if (IsKeptLoaded(contents)) return true;
  tabs::TabInterface* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  return tab && tab->IsPinned() && SiteMayNotify(contents);
}

bool UnloadTab(tabs::TabInterface* tab) {
  // Chromium lets an explicit (EXTERNAL) discard through without checks, so
  // the protections that hold regardless are checked here first.
  if (!tab || TabUnloadBlock(tab)) return false;
  // On screen, with sound, or on a page that may ask first: the window leaves the page and it is asked, or it would load again at once, or be lost. A Favorite goes back to its
  // saved address; a pin stays on the page it is on, as it does when it is unloaded with nothing going on.
  const bool favorite = IsFavorite(tab->GetContents());
  if ((favorite || TabInUse(tab)) && UnloadPin(tab, /*to_saved_page=*/favorite)) return true;
  auto* lifecycle =
      resource_coordinator::TabLifecycleUnitExternal::FromWebContents(tab->GetContents());
  return lifecycle &&
         lifecycle->DiscardTab(mojom::LifecycleUnitDiscardReason::EXTERNAL);
}

}  // namespace crescent
