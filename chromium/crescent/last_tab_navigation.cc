// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/last_tab_navigation.h"

#include "base/containers/flat_set.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/last_tab_policy.h"
#include "crescent/start_page_urls.h"

namespace crescent {
namespace {

const int kBlankEntryKey = 0;

struct BlankEntryMark : base::SupportsUserData::Data {
  std::unique_ptr<Data> Clone() override {
    return std::make_unique<BlankEntryMark>();
  }
};

class BlankHistoryObserver : public content::WebContentsObserver,
                             public content::WebContentsUserData<BlankHistoryObserver> {
 public:
  void ReadyToCommitNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame())
      committing_.insert(handle->GetNavigationId());
  }

  void DidFinishNavigation(content::NavigationHandle* handle) override {
    committing_.erase(handle->GetNavigationId());
    // A newly added route needs the renderer's updated history index and length.
    if (left_blank_ && handle->IsInPrimaryMainFrame() && handle->HasCommitted() &&
        AddedSameDocumentEntry(handle->IsSameDocument(), handle->DidReplaceEntry(),
                               handle->IsHistory())) {
      web_contents()->RemoveUserData(UserDataKey());
      return;
    }
    const auto* current = web_contents()->GetController().GetLastCommittedEntry();
    if (current && LeftGeneratedBlank(handle->IsInPrimaryMainFrame(),
            handle->IsSameDocument(), handle->HasCommitted(), id_, current->GetUniqueID()))
      left_blank_ = true;
    SchedulePrune();
  }

  void DocumentOnLoadCompletedInPrimaryMainFrame() override { SchedulePrune(); }
  void DidStopLoading() override { SchedulePrune(); }

  void SawStoredDestination() {
    left_blank_ = true;
    SchedulePrune();
  }

  void DidCloneToNewWebContents(content::WebContents*, content::WebContents* clone) override {
    ObserveLastTabBlank(*clone);
  }

 private:
  friend class content::WebContentsUserData<BlankHistoryObserver>;
  BlankHistoryObserver(content::WebContents* contents, int id)
      : content::WebContentsObserver(contents),
        content::WebContentsUserData<BlankHistoryObserver>(*contents), id_(id) {}

  void SchedulePrune() {
    if (!left_blank_ || scheduled_) return;
    scheduled_ = true;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&BlankHistoryObserver::Prune, weak_.GetWeakPtr()));
  }

  void Prune() {
    scheduled_ = false;
    auto& controller = web_contents()->GetController();
    // A history broadcast also reaches the speculative renderer. Wait for any
    // commit IPC already in flight, so its renderer cannot observe an obsolete
    // length after installing the new document.
    if (!committing_.empty()) return;
    // Wait for the destination's load handlers, including their history IPCs.
    // Discarded and lazily restored controllers can already contain a later
    // committed page without a live document to wait for.
    if (web_contents()->GetPrimaryMainFrame()->IsRenderFrameLive() &&
        !web_contents()->IsDocumentOnLoadCompletedInPrimaryMainFrame())
      return;
    // The two-entry fast path preserves a new pending navigation. Deleting
    // one of three or more entries discards pending entries, and an indexed
    // history traversal precludes either kind of prune until it settles.
    if (!controller.CanPruneAllButLastCommitted() ||
        (controller.GetEntryCount() > 2 && controller.GetPendingEntry()))
      return;
    const int current = controller.GetLastCommittedEntry()->GetUniqueID();
    if (current == id_) return;
    auto weak = weak_.GetWeakPtr();
    controller.DeleteNavigationEntries(base::BindRepeating(
        [](int marked, int current, content::NavigationEntry* entry) {
          return CanDeleteGeneratedBlank(marked, current, entry->GetUniqueID(),
                                         HasLastTabBlankMark(*entry));
        }, id_, current));
    if (weak) web_contents()->RemoveUserData(UserDataKey());
  }

  const int id_;
  base::flat_set<int64_t> committing_;
  bool left_blank_ = false;
  bool scheduled_ = false;
  base::WeakPtrFactory<BlankHistoryObserver> weak_{this};
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(BlankHistoryObserver);

}  // namespace

void MarkLastTabBlank(content::NavigationEntry& entry) {
  entry.SetUserData(&kBlankEntryKey, std::make_unique<BlankEntryMark>());
}

bool HasLastTabBlankMark(const content::NavigationEntry& entry) {
  return entry.GetUserData(&kBlankEntryKey) && entry.GetVirtualURL().spec() == kStartPageBlankURL;
}

void ObserveLastTabBlank(content::WebContents& contents) {
  auto& controller = contents.GetController();
  for (int i = 0; i < controller.GetEntryCount(); ++i) {
    auto* entry = controller.GetEntryAtIndex(i);
    if (!HasLastTabBlankMark(*entry)) continue;
    auto* observer = BlankHistoryObserver::GetOrCreateForWebContents(&contents, entry->GetUniqueID());
    if (i < controller.GetLastCommittedEntryIndex())
      observer->SawStoredDestination();
    return;
  }
  auto* pending = controller.GetPendingEntry();
  if (pending && HasLastTabBlankMark(*pending))
    BlankHistoryObserver::CreateForWebContents(&contents, pending->GetUniqueID());
}

}  // namespace crescent
