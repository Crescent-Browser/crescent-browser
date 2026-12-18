// Copyright 2026 Crescent Authors. MIT License.
// A device's side of transport v2 (SPEC 10): signed requests, verified answers, pairing, and the sync loop of SPEC 7.3a. It is what the fake phone
// and the end-to-end tests use; the iOS app does the same in Swift over URLSession with the same core underneath. The transport is a function, so
// any network stack fits.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "native/core/sync/core.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/hub_server.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

// Sends one request and returns the answer; status 0 means the network failed.
using Transport = std::function<HttpResponse(const HttpRequest& request)>;

// The receive-only socket uses the same proof as a signed GET. The host
// verifies the empty 101 response before it listens for hints.
struct HostedWatchRequest {
  HttpRequest request;
  Bytes hub_key;
  bool VerifyUpgrade(const Crypto& crypto, int status,
                     const std::string& hub_signature) const;
};

class HubClient {
 public:
  HubClient(const Crypto* crypto, DeviceCore* core, Transport transport, std::function<int64_t()> clock,
            std::string route_prefix = {}, Bytes hub_key = {})
      : crypto_(crypto), core_(core), transport_(std::move(transport)),
        clock_(std::move(clock)), route_prefix_(std::move(route_prefix)),
        hub_key_(std::move(hub_key)) {}

  // How much one Sync may do before it reports {"complete":false}: pages of the journal pulled, rounds of (pull, send), envelopes sent per round.
  struct Limits { int pages = 64; int rounds = 6; int batch = 100; };
  Limits limits;

  // From a scanned code to a paired, bootstrapped device. `poll` is called between status checks (sleep, or let a test drive the desktop).
  // Returns {"ok":true,"checkNumber":…} when it is waiting for the person (state "pending") or {"ok":true,"state":"approved"} when done.
  Json PairStart(const std::string& qr_text, const std::string& name, const std::string& platform);
  Json PairPoll();  // asks the Hub for the answer; installs it and bootstraps when approved
  // Pulls and applies the journal up to the Hub's head, acknowledges, then pushes the outbox in order. Bootstraps first when pairing was accepted and
  // the bootstrap has not happened yet, and again when the cursor fell behind the compaction. Always bounded work: {"ok":true,"complete":false} means
  // more is left to do (a page or round budget ran out, the Hub said RATE_LIMITED or UNAVAILABLE, or it stopped the outbox: "stopped"), so the caller
  // schedules another call; "blocked" is an entry this version cannot read ("UPDATE_REQUIRED"...). Nothing is pushed before the pull reached the head.
  // `push` false: the pull only (the journal is applied and acknowledged, the outbox is left as it is; `complete` says the Hub's head was reached).
  Json Sync(bool push = true);
  // A long poll: asks the Hub whether anything is after this device's cursor, and lets it wait up to `wait_seconds` (clamped to 1..3, so that one request ends inside the transport's own
  // request limit) for something to arrive before it answers. Applies nothing and sends nothing. {"ok":true,"changed":bool} (`changed`: entries are waiting, or the cursor is stale and
  // a pull has to bootstrap again), or what Call answers for a failure (status 0 / UNAVAILABLE when the Hub did not answer).
  Json Watch(int wait_seconds);
  std::optional<HostedWatchRequest> PrepareHostedWatch();
  // A signed GET /v2/handover for a place this device does not trust yet, which the caller sends itself (desktop_replica.h, ChainAt).
  HttpRequest HandoverRequest() { return MakeSignedRequest("GET", "/v2/handover", {}); }
  // A signed call: returns {"status":n,"body":{…}} (status 0 and "error":"UNAVAILABLE" when the network failed or the answer's signature is wrong).
  Json Call(const std::string& method, const std::string& target, const Json* body);
  // Checkpoint and ship a snapshot (a phone does this rarely).
  Json PutSnapshot();
  // Files (SPEC 8.8): the sealed bytes travel raw. Each answers the Hub's {"ok":…}: PutFile {"stored":bool}, DeleteFile {"deleted":bool}, ListFiles
  // {"blobs":[{hash,bytes}]}, every file, fetched `page` at a time; GetFile fills `sealed` with bytes whose SHA-256 is `hash` (other bytes are
  // BLOB_MISMATCH: the Hub is not trusted with them).
  Json PutFile(const std::string& hash, const Bytes& sealed);
  Json GetFile(const std::string& hash, Bytes* sealed);
  Json DeleteFile(const std::string& hash);
  Json ListFiles(int64_t page = 1000);

 private:
  HttpRequest MakeSignedRequest(const std::string& method, const std::string& target, std::string body);
  // Sends a signed request and verifies the signed answer. With `raw`, an octet-stream answer goes there instead of "body".
  Json Signed(const std::string& method, const std::string& target, std::string body, std::string* raw);
  Json BootstrapNow();
  void AckCursor();
  static Json Unanswered(const Json& answer, const std::string& what);
  const Crypto* crypto_;
  DeviceCore* core_;
  Transport transport_;
  std::function<int64_t()> clock_;
  const std::string route_prefix_;
  std::string pairing_id_;
  Bytes hub_key_;
  int64_t acked_ = 0;  // the cursor the Hub last confirmed it has from us
};

}  // namespace crescent::sync
