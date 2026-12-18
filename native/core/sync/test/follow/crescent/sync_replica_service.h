// Copyright 2026 Crescent Authors. MIT License.
// A stand-in for chromium/crescent/sync_replica_service.h over one replica the test holds (see ../base/time/time.h): the calls hosted_follow_core.cc makes, answered as the real
// ones answer them.
#ifndef CRESCENT_TEST_FOLLOW_SYNC_REPLICA_SERVICE_H_
#define CRESCENT_TEST_FOLLOW_SYNC_REPLICA_SERVICE_H_

#include <atomic>
#include <functional>
#include <memory>
#include <string>

#include "base/memory/scoped_refptr.h"
#include "base/time/time.h"
#include <native/core/sync/desktop_replica.h>

namespace crescent {

struct LentReplica {
  sync::DesktopReplica* replica;
};

// The sync service: here, whatever the test answers with.
class HostedNetwork {
 public:
  std::function<sync::HttpResponse(const sync::HttpRequest&)> answer;
  std::string realm() const { return "production"; }
};

inline sync::HttpResponse SendMoveRequest(scoped_refptr<HostedNetwork> network, std::shared_ptr<std::atomic<bool>> cancelled, base::TimeDelta,
                                          const std::function<bool()>& gave_up, const sync::HttpRequest& request) {
  if (*cancelled || gave_up()) return sync::HttpResponse{.status = 0, .headers = {}, .body = {}};
  return network->answer(request);
}

class SyncReplicaService {
 public:
  explicit SyncReplicaService(sync::DesktopReplica* replica) : replica_(replica) {}
  bool Lend(base::TimeDelta, const std::function<void(const LentReplica&)>& use) {
    use(LentReplica{replica_});
    return true;
  }
  std::string Status() const { return sync::CanonicalJson(replica_->Status()); }
  std::string CallText(const std::string& action, const std::string& args) { return replica_->CallText(action, args); }

 private:
  sync::DesktopReplica* replica_;
};

}  // namespace crescent

#endif
