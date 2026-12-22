// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/history_source_browser.h"

#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/task/cancelable_task_tracker.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "components/history/core/browser/history_service.h"
#include "components/history/core/browser/history_service_observer.h"
#include "components/history/core/browser/history_types.h"
#include "components/keyed_service/core/service_access_type.h"

namespace crescent {

namespace {

class BrowserHistorySource : public HistorySource, public history::HistoryServiceObserver {
 public:
  explicit BrowserHistorySource(history::HistoryService* service) : service_(service) { observation_.Observe(service); }
  BrowserHistorySource(const BrowserHistorySource&) = delete;
  BrowserHistorySource& operator=(const BrowserHistorySource&) = delete;
  ~BrowserHistorySource() override = default;

  void Query(const std::string& host, base::Time since, int max, base::CancelableTaskTracker* tracker, Visits done) override {
    if (!service_ || host.empty() || max <= 0) return;
    history::QueryOptions options;
    options.hostname_suffix = host;
    options.max_count = max;
    options.begin_time = since;
    options.policy_for_404_visits = history::VisitQuery404sPolicy::kExclude404s;
    // No text: Chromium's text search looks through the addresses of every site.
    service_->QueryHistory(std::u16string(), options, base::BindOnce(&BrowserHistorySource::Answer, std::move(done)), tracker ? tracker : &tracker_);
  }

  base::CallbackListSubscription OnDeleted(base::RepeatingClosure callback) override { return deleted_.Add(std::move(callback)); }

  // history::HistoryServiceObserver:
  void OnHistoryDeletions(history::HistoryService*, const history::DeletionInfo&) override { deleted_.Notify(); }
  void HistoryServiceBeingDeleted(history::HistoryService*) override {
    tracker_.TryCancelAll();
    observation_.Reset();
    service_ = nullptr;
  }

 private:
  static void Answer(Visits done, history::QueryResults results) {
    std::vector<HistoryVisit> visits;
    visits.reserve(results.size());
    for (const history::URLResult& result : results) visits.push_back({result.url().spec(), result.title(), result.visit_time()});
    std::move(done).Run(std::move(visits));
  }

  raw_ptr<history::HistoryService> service_;
  base::CancelableTaskTracker tracker_;
  base::RepeatingClosureList deleted_;
  base::ScopedObservation<history::HistoryService, history::HistoryServiceObserver> observation_{this};
};

}  // namespace

std::unique_ptr<HistorySource> MakeHistorySource(Profile* profile) {
  if (!profile || !profile->IsRegularProfile()) return nullptr;
  history::HistoryService* service = HistoryServiceFactory::GetForProfile(profile, ServiceAccessType::EXPLICIT_ACCESS);
  return service ? std::make_unique<BrowserHistorySource>(service) : nullptr;
}

}  // namespace crescent
