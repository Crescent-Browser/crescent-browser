// Copyright 2026 Crescent Authors. MIT License.
// When the browser's state is sent to the Hub (phone_sync.cc): pure, with the caller's clock, so the rules can be checked without a browser (phone_sync_collect_smoke).
#ifndef CRESCENT_PHONE_SYNC_GATE_H_
#define CRESCENT_PHONE_SYNC_GATE_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <set>
#include <string>

namespace crescent::phone_sync {

// Which Profiles have had a phone's changes brought in since the browser could last read them. A round of applying (phone_sync.cc) takes only the Profiles that can be read
// then: one with no window, or still being restored, is left out, and the Hub tells of a change once. So a Profile that becomes readable is owed a round, which runs before
// what the browser has is sent.
class ApplyCoverage {
 public:
  ApplyCoverage();
  ~ApplyCoverage();

  // A look at the browser: `covered` are the Profiles it can read now. True while one of them has had no round since it became readable.
  bool Due(const std::set<std::string>& covered) {
    for (auto it = done_.begin(); it != done_.end();) {
      it = covered.count(*it) ? std::next(it) : done_.erase(it);  // gone from view: owed one again when it is back
    }
    return !std::includes(done_.begin(), done_.end(), covered.begin(), covered.end());
  }
  // A round has brought the Hub's tree into the Profiles in `covered`, and no others.
  void Done(const std::set<std::string>& covered) { done_ = covered; }
  // The Profiles the last round reached that can still be read (Due): what the browser has of them is not behind the Hub.
  const std::set<std::string>& reached() const { return done_; }
  void Reset() { done_.clear(); }

 private:
  std::set<std::string> done_;
};

inline ApplyCoverage::ApplyCoverage() = default;
inline ApplyCoverage::~ApplyCoverage() = default;

// When what the browser has is sent to the Hub. The caller looks at the browser every few seconds and gives each look to Observe; the rules (pure, with the caller's clock) are here so that they
// can be checked without a browser.
//  - What has just changed has to hold still: the structure (page titles left out) must be the same for kStableLooks looks after the first, so windows being restored, a burst of pins and a
//    drag are not sent half done, and a title that changes at every look does not hold anything back. While the library itself (pins, folders, Spaces, deletions) has something unsent only the library has
//    to hold still: open tabs that keep changing their address never hold back what the person did.
//  - Something new then waits until kGapMs after the last send, so a page title that keeps changing is not sent for ever; a pass that follows a send to confirm that same snapshot does not
//    wait, but one that would send something newer does (a title that changes at every look makes ops at every send, and is not to be sent at every pass).
//  - A send that ends with ops (the Hub may not have taken them all) is followed by another pass, kPasses at most, then it is left until the browser changes.
//  - A send that fails is not tried again for kBackoffLooks looks.
//  - A send after which a deletion marker is still open (the Hub has not shown the thing in the Trash yet, or the marker was refused) does not make the snapshot "sent": it is sent again, each time after
//    a longer wait (kGapMs, twice that, ... at most kGapMs << kMaxOwedShift), until the markers have ended. Nothing else would ask for it.
//  - What the Hub is known to have is only ever the snapshot of a send that has finished: while a send is under way, or between its passes, no snapshot counts as sent, so a browser that goes back
//    to what it was before that send (an undo) is sent again and not taken for being in step.
class PublishGate {
 public:
  static constexpr int kStableLooks = 2;
  static constexpr int kPasses = 3;
  static constexpr int kBackoffLooks = 6;
  static constexpr int64_t kGapMs = 15000;
  static constexpr int kMaxOwedShift = 5;  // 8 minutes at most between two sends that wait for a marker to end

  enum class Look { kNothing, kSend };

  PublishGate();
  ~PublishGate();

  // One look at the browser: `key` is all of the snapshot, `structure` the same with page titles left out, `library` that with the open tabs left out too. kSend: the caller sends it now and tells Done
  // how it went.
  Look Observe(uint64_t key, uint64_t structure, uint64_t library, int64_t now_ms) {
    if (in_flight_) {
      return Look::kNothing;
    }
    if (backoff_ > 0) {
      --backoff_;
      return Look::kNothing;
    }
    if (key == sent_key_) {
      urgent_ = false;
      return Look::kNothing;
    }
    if (!urgent_) {  // (a window was just closed: what was changed in it goes now, without holding still or waiting out the gap; nothing more can be done to it there)
      const uint64_t moving = library != sent_library_ ? library : structure;
      if (moving != seen_) {
        seen_ = moving;
        stable_looks_ = 0;
        return Look::kNothing;
      }
      if (++stable_looks_ < kStableLooks) {
        return Look::kNothing;
      }
      const bool confirming = passes_ > 0 && key == sending_key_;
      if (!confirming && last_send_ms_ >= 0 && now_ms - last_send_ms_ < (kGapMs << owed_)) {
        return Look::kNothing;
      }
    }
    last_send_ms_ = now_ms;
    in_flight_ = true;
    invalidated_ = false;
    sending_key_ = key;
    sending_library_ = library;
    sent_key_ = 0;
    return Look::kSend;
  }

  // The send that Observe asked for has ended: `failed` (nothing is known), the ops it sent, and `markers_open`: a deletion marker of the snapshot has not ended (no default: whoever sends says so).
  void Done(bool failed, size_t ops, bool markers_open) {
    in_flight_ = false;
    const bool invalidated = invalidated_;
    invalidated_ = false;
    if (failed) {  // (what was urgent still is: it goes when the wait is over)
      passes_ = 0;
      backoff_ = kBackoffLooks;
      return;
    }
    urgent_ = false;
    if (ops > 0 && ++passes_ < kPasses) {
      return;
    }
    passes_ = 0;
    owed_ = markers_open ? std::min(owed_ + 1, kMaxOwedShift) : 0;
    sent_key_ = invalidated || markers_open ? 0 : sending_key_;
    sent_library_ = sent_key_ ? sending_library_ : 0;
  }

  // The browser was changed by what the Hub holds (an apply round made something): the Hub is no longer known to be in step with the last snapshot that was sent. Without this, a browser that is
  // changed by the Hub and then changed back by the person (a Space another device made, then deleted here) reads as "the state that was sent", and is never sent.
  // One that comes while a send is under way is remembered: that send's snapshot was taken before the browser changed, so its Done must not make it "the snapshot the Hub holds".
  void Invalidate() {
    sent_key_ = sent_library_ = 0;
    if (in_flight_) invalidated_ = true;
  }

  // The next look that sees something unsent sends it at once, and so does the first one after a wait when that send fails.
  void Urge() { urgent_ = true; }
  bool in_flight() const { return in_flight_; }
  // For the QA trace: why the last look said nothing.
  uint64_t sent_key() const { return sent_key_; }
  int backoff() const { return backoff_; }
  int stable_looks() const { return stable_looks_; }
  int64_t last_send_ms() const { return last_send_ms_; }
  void Reset() { *this = PublishGate(); }

 private:
  uint64_t seen_ = 0;            // what has to hold still, at the last look: the library's key while it has something unsent, else the structure
  int stable_looks_ = 0;         // looks in a row that saw the same as the look before
  int64_t last_send_ms_ = -1;    // when the last send began; -1 for none
  uint64_t sent_key_ = 0;        // the snapshot the Hub is known to be in step with; 0 for none
  uint64_t sending_key_ = 0;     // the snapshot being sent
  uint64_t sent_library_ = 0, sending_library_ = 0;  // the same for the library's part of it
  int passes_ = 0;               // passes in a row that still had ops
  int backoff_ = 0;              // looks still to skip after a failure
  int owed_ = 0;                 // sends in a row that ended with a marker still open (the wait before the next is kGapMs << owed_)
  bool in_flight_ = false;
  bool urgent_ = false;          // Urge
  bool invalidated_ = false;     // an apply round changed the browser while the send under way was being made
};

inline PublishGate::PublishGate() = default;
inline PublishGate::~PublishGate() = default;

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_GATE_H_
