// Copyright 2026 Crescent Authors. MIT License.
// What the two features that read history ask of it (v0.2 step 7, row 23): an `unwatched` section of a page of yours and chrome.crescent.history. The browser's is
// history_source_browser.h, over one regular Profile's history on this computer; the smokes have a stand-in. A Private or Guest window has none. UI thread. An answer
// runs later, never inside the call, and not at all once the source is gone.
#ifndef CRESCENT_HISTORY_SOURCE_H_
#define CRESCENT_HISTORY_SOURCE_H_

#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/time/time.h"

namespace crescent {

struct HistoryVisit {
  HistoryVisit();
  HistoryVisit(std::string address, std::u16string page_title, base::Time visited);
  HistoryVisit(const HistoryVisit&);
  HistoryVisit& operator=(const HistoryVisit&);
  HistoryVisit(HistoryVisit&&);
  HistoryVisit& operator=(HistoryVisit&&);
  ~HistoryVisit();

  std::string url;
  std::u16string title;
  base::Time last_visit;
};

class HistorySource {
 public:
  using Visits = base::OnceCallback<void(std::vector<HistoryVisit>)>;
  virtual ~HistorySource() = default;
  // The addresses of `host` and of the names under it (Chromium's history has no narrower question) that were visited as pages since `since` (null: any time), the
  // newest first, each once, at most `max`: no frame, no redirect's start, no page that answered 404. This one rule is what both features see.
  // `tracker` cancels the question and drops its answer; null: it lasts as long as the source.
  virtual void Query(const std::string& host, base::Time since, int max, base::CancelableTaskTracker* tracker, Visits done) = 0;
  // `callback` runs after any history was deleted, by the person or by its age.
  virtual base::CallbackListSubscription OnDeleted(base::RepeatingClosure callback) = 0;
};

}  // namespace crescent

#endif  // CRESCENT_HISTORY_SOURCE_H_
