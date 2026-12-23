// Copyright 2026 Crescent Authors. MIT License.
// Which blocker stops ads and trackers in a Profile: the blocking pack (blocking_pack.h) or the blocker in the app, the "floor". One of them does, and changing over is
// what this decides; content_blocking_mirror.cc tells it what happened and does what it says. Standard library only, so tests/CMake runs it.
//
// - The pack is trusted once it has acknowledged the browser's latest write, and that write told it to block. The floor then leaves ads and trackers to it and keeps the cookie
//   banners. Switching ad blocking off takes the pack out of charge there and then: that it can let everything through says nothing of whether it can block, so when blocking
//   is wanted again the floor starts at once and the pack takes over when it has answered to that.
// - The pack's rules work before its worker has started, so at a start the last state is believed while the pack is waited for: an ordinary start does not install and then
//   remove the floor's 15,000 rules.
// - A pack that stays silent is switched off and only then does the floor take over. It may be blocking all the same, and nobody could stop it: its switches go
//   through the worker that does not answer, and it is not on the extensions page. The next start switches it on again, which gives it another chance.
// - A pack that is gone (removed, crashed, never installed) leaves the floor at once; one that is being replaced by a newer version gets the same wait to come back.
#pragma once

namespace crescent {

// How long the pack may take. To be there at all, or to answer once it has answered before: not long. To give the first answer after it was loaded: its worker has to start, which on
// a busy computer can take far longer than usual, while its rules are already at work and nothing is lost by waiting.
inline constexpr int kPackStartSeconds = 120;
inline constexpr int kPackWaitSeconds = 20;

class BlockingHandover {
 public:
  struct Actions {
    bool write = false;         // write the state to both blockers again: what the floor is to block has changed, or the pack needs telling
    int wait_seconds = 0;       // (re)start the wait for the pack's acknowledgment of the latest write; 0: leave it as it is
    bool stop_waiting = false;
    bool disable_pack = false;  // before the write
    bool save = false;          // pack_blocks() changed: keep it for the next start
  };

  explicit BlockingHandover(bool pack_blocked_last_time) : pack_blocks_(pack_blocked_last_time) {}

  // The pack blocks ads and trackers and the floor does not.
  bool pack_blocks() const { return pack_blocks_; }
  bool pack_loaded() const { return pack_loaded_; }

  // The Profile's blockers are being looked after from now on. PackLoaded follows when the pack is already there.
  Actions Started() { return pack_blocks_ ? Actions{.wait_seconds = kPackWaitSeconds} : Actions{}; }

  Actions PackLoaded() {
    pack_loaded_ = true;
    answered_ = false;
    return Actions{.write = true, .wait_seconds = kPackStartSeconds};
  }

  Actions PackUnloaded(bool being_replaced) {
    pack_loaded_ = false;
    if (being_replaced && pack_blocks_) return Actions{.wait_seconds = kPackWaitSeconds};
    return LeaveToFloor(Actions{.stop_waiting = true});
  }

  // A switch or the list of sites changed and is about to be written to both. A pack that is not there cannot follow: the floor takes over at once, so that the page the person is
  // looking at is not reloaded with nobody blocking.
  Actions Changed(bool ads_wanted) {
    if (!pack_loaded_) return LeaveToFloor(Actions{.stop_waiting = true});
    Actions actions{.wait_seconds = answered_ ? kPackWaitSeconds : 0};  // still waiting for the first answer: that wait goes on, it does not start again
    if (!ads_wanted && pack_blocks_) {
      pack_blocks_ = false;
      actions.save = true;
    }
    return actions;
  }

  // The pack has applied the latest write, which told it to block ads or to block nothing.
  Actions PackAcknowledged(bool told_to_block) {
    if (!pack_loaded_) return Actions{};
    answered_ = true;
    Actions actions{.stop_waiting = true};
    if (pack_blocks_ != told_to_block) {
      pack_blocks_ = told_to_block;
      actions.write = actions.save = true;
    }
    return actions;
  }

  Actions WaitEnded() { return LeaveToFloor(Actions{.disable_pack = pack_loaded_}); }

 private:
  Actions LeaveToFloor(Actions actions) {
    if (pack_blocks_) actions.write = actions.save = true;
    pack_blocks_ = false;
    return actions;
  }

  bool pack_blocks_;
  bool pack_loaded_ = false;
  bool answered_ = false;  // since it was loaded
};

}  // namespace crescent
