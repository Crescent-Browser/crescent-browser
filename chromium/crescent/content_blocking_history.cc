// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/content_blocking_history.h"

#include <memory>

#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "components/history/core/browser/history_service.h"
#include "components/history/core/browser/history_service_observer.h"
#include "components/history/core/browser/history_types.h"
#include "components/user_prefs/user_prefs.h"
#include "content/public/browser/browser_context.h"
#include "crescent/content_blocking_prefs.h"

namespace crescent {
namespace {

const char kHistoryObserverKey[] = "crescent.content_blocking_history_observer";

class HistoryObserver : public base::SupportsUserData::Data, public history::HistoryServiceObserver {
 public:
  HistoryObserver(content::BrowserContext* context, history::HistoryService* history) : context_(context) { observation_.Observe(history); }

 private:
  void OnHistoryDeletions(history::HistoryService*, const history::DeletionInfo& info) override {
    if (!HistoryDeletionEmptiesSitesOff(info.IsAllHistory(), info.restrict_urls().has_value(), info.is_from_expiration())) return;
    ClearBlockingSitesOff(user_prefs::UserPrefs::Get(context_));
  }

  // The history service is a keyed service: it is deleted before this object (the Profile's user data) is.
  void HistoryServiceBeingDeleted(history::HistoryService*) override { observation_.Reset(); }

  raw_ptr<content::BrowserContext> context_;
  base::ScopedObservation<history::HistoryService, history::HistoryServiceObserver> observation_{this};
};

}  // namespace

void AttachSitesOffHistoryObserver(content::BrowserContext* context, history::HistoryService* history) {
  if (!context || !history || context->GetUserData(kHistoryObserverKey)) return;
  context->SetUserData(kHistoryObserverKey, std::make_unique<HistoryObserver>(context, history));
}

}  // namespace crescent
