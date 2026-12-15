// Copyright 2026 Crescent Authors. MIT License.
#pragma once
// How many anonymous `GET /v2/locate` (SPEC 10.7) a Hub answers. The route needs no authentication and costs a signature, a look at the network interfaces and a socket, so anyone on the network
// could otherwise keep the Hub's one request thread busy with it and starve the devices that sync. Two token buckets, both must have a token: one for each source address (a device looks a few times
// when its Hub moves, never continuously) and one for the whole Hub. A request that gets no token is answered 429 RATE_LIMITED before anything is signed; every other route is untouched.
// Pure: the caller gives the time, nothing here reads a clock or a socket.
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>

namespace crescent::sync {

struct LocateLimits {
  // One source address: a burst of this many, then one more every `peer_refill_ms`. A look tries at most 4 candidates, and looks are 5 s or more apart.
  int peer_burst = 6;
  int64_t peer_refill_ms = 2000;
  // The whole Hub, whoever asks.
  int global_burst = 30;
  int64_t global_refill_ms = 200;
  // Source addresses remembered at once; when the table is full the one that asked longest ago is forgotten (the global bucket still holds).
  size_t max_peers = 64;
};

class LocateBudget {
 public:
  explicit LocateBudget(LocateLimits limits = LocateLimits()) : limits_(limits) {}

  // Whether a request from `peer` (its address as text; empty: the host cannot say, so only the global bucket applies) at `now_ms` is answered. A refused request takes nothing from either bucket.
  bool Allow(const std::string& peer, int64_t now_ms) {
    Refill(&global_, limits_.global_burst, limits_.global_refill_ms, now_ms);
    if (global_.tokens_ms < limits_.global_refill_ms) return false;
    if (peer.empty()) {
      global_.tokens_ms -= limits_.global_refill_ms;
      return true;
    }
    auto found = peers_.find(peer);
    if (found == peers_.end()) {
      if (peers_.size() >= limits_.max_peers) Forget();
      found = peers_.emplace(peer, Bucket{static_cast<int64_t>(limits_.peer_burst) * limits_.peer_refill_ms, now_ms, true}).first;
    } else {
      Refill(&found->second, limits_.peer_burst, limits_.peer_refill_ms, now_ms);
    }
    if (found->second.tokens_ms < limits_.peer_refill_ms) return false;
    found->second.tokens_ms -= limits_.peer_refill_ms;
    global_.tokens_ms -= limits_.global_refill_ms;
    return true;
  }

  size_t peers() const { return peers_.size(); }

 private:
  // A bucket holds `tokens_ms`: how many milliseconds of refill it has banked, so that a token is `refill_ms` of them and nothing is fractional.
  struct Bucket {
    int64_t tokens_ms = 0;
    int64_t at_ms = 0;
    bool started = false;  // false until the first request: it finds the bucket full
  };
  static void Refill(Bucket* bucket, int burst, int64_t refill_ms, int64_t now_ms) {
    const int64_t capacity = static_cast<int64_t>(burst) * refill_ms;
    if (!bucket->started) {
      bucket->started = true;
      bucket->tokens_ms = capacity;
      bucket->at_ms = now_ms;
    }
    const int64_t elapsed = std::max<int64_t>(0, now_ms - bucket->at_ms);  // (a clock that went back gives nothing, and takes nothing)
    bucket->tokens_ms = std::min(capacity, bucket->tokens_ms + elapsed);
    bucket->at_ms = std::max(bucket->at_ms, now_ms);
  }
  void Forget() {
    auto oldest = peers_.begin();
    for (auto it = peers_.begin(); it != peers_.end(); ++it) {
      if (it->second.at_ms < oldest->second.at_ms) oldest = it;
    }
    peers_.erase(oldest);
  }

  LocateLimits limits_;
  Bucket global_;
  std::map<std::string, Bucket> peers_;
};

}  // namespace crescent::sync
