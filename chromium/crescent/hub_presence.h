// Copyright 2026 Crescent Authors. MIT License.
// The number behind the Hub indicator (sync_status_policy.h, prism_views.cc): how many other devices are connected to the Hub that runs on this Mac, kept up to date while it runs. It asks the
// running Hub for its devices (PhoneSync::AskDevices: the core's "devices" action, which lists each active device with the time of the last call the Hub counted) every few seconds and at once
// when the Hub's state changes (a device paired or removed, the Hub starting or stopping), counts those seen lately (hub_presence_policy.h says what "connected right now" can mean) and tells
// whoever subscribed when the number changes. Nothing is asked while no Hub runs or nobody subscribed. All on the UI thread. Header only: the browser's source list lives in patches, and this is
// used by one file (prism_views.cc).
#ifndef CRESCENT_HUB_PRESENCE_H_
#define CRESCENT_HUB_PRESENCE_H_

#include <optional>
#include <string>
#include <utility>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/hub_presence_policy.h"
#include "crescent/hub_presence_read.h"
#include "crescent/phone_sync.h"

namespace crescent::hub_presence {

class HubPresence {
 public:
  // Defined in prism_views.cc, the one file that uses this: one instance, and the constructor and destructor out of line, as Chromium's style requires.
  static HubPresence* Get();

  // The other devices connected to this Mac's Hub now; 0 while no Hub runs.
  int connected() const { return connected_; }

  // `changed` runs when the number does. The first look is made at once; the subscription ends the looking when it is the last.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed) {
    base::CallbackListSubscription subscription = callbacks_.Add(std::move(changed));
    Follow();
    return subscription;
  }

 private:
  friend class base::NoDestructor<HubPresence>;
  static constexpr base::TimeDelta kLookEvery = base::Seconds(5);

  HubPresence();
  ~HubPresence();

  static bool HubRuns() { return phone_sync::PhoneSync::Get()->view().kind == phone_sync::View::Kind::kOn; }

  // The Hub's state or the subscribers changed: look now and go on looking, or stop.
  void Follow() {
    if (!HubRuns() || callbacks_.empty()) {
      timer_.Stop();
      Set(0);
      return;
    }
    if (!timer_.IsRunning()) timer_.Start(FROM_HERE, kLookEvery, base::BindRepeating(&HubPresence::Look, base::Unretained(this)));
    Look();
  }
  void Look() {
    if (asking_ || !HubRuns()) return;
    asking_ = true;
    phone_sync::PhoneSync::Get()->AskDevices(base::BindOnce(&HubPresence::Answered, weak_.GetWeakPtr()));
  }
  void Answered(std::string answer) {
    asking_ = false;
    if (!HubRuns()) {
      Set(0);
      return;
    }
    if (std::optional<Reading> reading = ReadDevices(answer)) Set(ConnectedNow(*reading, base::Time::Now().InMillisecondsSinceUnixEpoch()));
  }
  void Set(int next) {
    if (next == connected_) return;
    connected_ = next;
    callbacks_.Notify();
  }

  int connected_ = 0;
  bool asking_ = false;
  base::RepeatingTimer timer_;
  base::RepeatingClosureList callbacks_;
  base::CallbackListSubscription phone_sync_;
  base::WeakPtrFactory<HubPresence> weak_{this};
};

}  // namespace crescent::hub_presence

#endif  // CRESCENT_HUB_PRESENCE_H_
