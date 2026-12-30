// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/residency.h"

#include "chrome/browser/media/webrtc/media_capture_devices_dispatcher.h"
#include "chrome/browser/media/webrtc/media_stream_capture_indicator.h"
#include "chrome/browser/resource_coordinator/lifecycle_unit_state.mojom.h"
#include "chrome/browser/resource_coordinator/tab_lifecycle_unit_external.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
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
    if (auto* data = model->GetSplitData(*split)) {
      for (auto* pane : data->ListTabs()) facts.visible_split_pane |= pane->IsActivated();
    }
  }
  facts.playing_media = contents->IsCurrentlyAudible();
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
  facts.favorite = tab->IsPinned() && IsFavorite(contents);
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

std::optional<UnloadBlock> TabUnloadBlock(tabs::TabInterface* tab) {
  return ManualUnloadBlock(TabResidencyFacts(tab));
}

bool MayUnloadOnItsOwn(content::WebContents* contents) {
  tabs::TabInterface* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  return !tab || !AutomaticUnloadBlock(TabResidencyFacts(tab));
}

namespace {
// The person asked to unload this page (UnloadFavorite). Off again when the page, or the person, answers "stay".
class UnloadRequest : public content::WebContentsObserver, public content::WebContentsUserData<UnloadRequest> {
 public:
  ~UnloadRequest() override = default;
  bool asked = false;
  void BeforeUnloadFired(bool proceed) override { asked = asked && proceed; }
  void BeforeUnloadDialogCancelled() override { asked = false; }

 private:
  friend class content::WebContentsUserData<UnloadRequest>;
  explicit UnloadRequest(content::WebContents* contents)
      : content::WebContentsObserver(contents), content::WebContentsUserData<UnloadRequest>(*contents) {}
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(UnloadRequest);
}  // namespace

bool UnloadAsked(content::WebContents* contents) {
  const UnloadRequest* request = contents ? UnloadRequest::FromWebContents(contents) : nullptr;
  return request && request->asked;
}

void UnloadAskedDone(content::WebContents* contents) {
  if (UnloadRequest* request = contents ? UnloadRequest::FromWebContents(contents) : nullptr) request->asked = false;
}

void UnloadFavorite(tabs::TabInterface* tab) {
  BrowserWindowInterface* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  TabStripModel* model = window ? window->GetTabStripModel() : nullptr;
  if (!model || model->GetIndexOfTab(tab) == TabStripModel::kNoTab || !tab->IsPinned() || tab->IsSplit()) return;
  content::WebContents* contents = tab->GetContents();
  UnloadRequest::CreateForWebContents(contents);  // (nothing when it is there already)
  UnloadRequest::FromWebContents(contents)->asked = true;
  model->CloseWebContents(contents, TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
}

bool StaysLoaded(content::WebContents* contents) {
  if (IsKeptLoaded(contents)) return true;
  tabs::TabInterface* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  return tab && tab->IsPinned() && IsFavorite(contents);
}

bool UnloadTab(tabs::TabInterface* tab) {
  // Chromium lets an explicit (EXTERNAL) discard through without checks, so
  // the protections that hold regardless are checked here first.
  if (!tab || TabUnloadBlock(tab)) return false;
  // A Favorite may be on screen: the window leaves it first, or the page would load again at once.
  if (tab->IsPinned() && !tab->IsSplit() && IsFavorite(tab->GetContents()) && !SavedURL(tab->GetContents()).is_empty()) {
    UnloadFavorite(tab);
    return true;
  }
  auto* lifecycle =
      resource_coordinator::TabLifecycleUnitExternal::FromWebContents(tab->GetContents());
  return lifecycle &&
         lifecycle->DiscardTab(mojom::LifecycleUnitDiscardReason::EXTERNAL);
}

}  // namespace crescent
