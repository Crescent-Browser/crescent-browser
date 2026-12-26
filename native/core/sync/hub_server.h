// Copyright 2026 Crescent Authors. MIT License.
// The Hub's transport v2 (SPEC 10) as a pure request handler: authenticate a signed request, route it to the Hub (and to the desktop's pairing), sign
// the answer. No sockets here: the desktop browser feeds it from Chromium's network stack, tests and tools from http.h. Calls must not overlap.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "native/core/sync/core.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/json.h"
#include "native/core/sync/locate_budget.h"

namespace crescent::sync {

struct HttpRequest {
  std::string method;                          // "GET", "POST", "PUT"
  std::string target;                          // path and query, as sent
  std::map<std::string, std::string> headers;  // names in lower case
  std::string body;
  // Set on a push that must not go once this computer has begun to sign out (DesktopReplica::Config::publish_held). A transport that starts the request later, on another thread, asks it just before: true, and it is
  // not sent.
  std::function<bool()> withheld{};
  // Who sent it, the address of the connection as text ("192.168.0.7"), when the host knows; empty otherwise. Used only to budget the anonymous routes (locate_budget.h); never part of any signature.
  std::string peer;
};
struct HttpResponse {
  int status = 200;
  std::map<std::string, std::string> headers;
  std::string body;
  // > 0: nothing to say yet. The host may hold the connection up to this long and call Handle again with `continuation` = true when the journal or the
  // pairing changes (the request was authenticated already, so its nonce is not checked twice).
  int64_t wait_ms = 0;
};

// The most body bytes a request to `target` may carry (SPEC 10: 1 MiB, 48 MiB for the snapshot and bootstrap routes, 12 MiB for a file). A listener checks the
// declared length against this before it reads the body; Handle refuses a longer body too.
size_t RequestBodyLimit(const std::string& target);
// The most body bytes an answer to a request for `target` may carry (SPEC 10 and 8.8: 1 MiB, 48 MiB for the snapshot, bootstrap and pairing-status
// answers, 12 MiB for a file). A client checks the declared length against this before it reads the body, as the phone's does.
size_t ResponseBodyLimit(const std::string& target);

struct HubServerEvents {
  std::function<void(const Json& pairing)> pairing_request;                      // {pairingId, name, platform, checkNumber, device}: show it to the person
  std::function<void(const std::vector<std::string>& changed, const Json& conflicts)> state_changed;  // the desktop's own tree changed through the journal
  std::function<void(const std::string& line)> log;
  // The move of the Hub (SPEC 8.9) changed through a call of another device: the move as the Hub keeps it, or null when it ended.
  std::function<void(const Json& move)> move_changed;
  // What a device called itself, for the list of devices a move leaves behind: {"name","platform"}, or null when unknown.
  std::function<Json(const std::string& device)> device_label;
  // The addresses this Hub is listening on right now, each "ipv4:port" (its private IPv4 addresses and its port). `GET /v2/locate` (SPEC 10.7) signs them, so a joined Mac that finds an
  // address by Bonjour can tell that it is one this Hub itself stands behind and not a relay in front of it. Called on the request's thread. Empty (not set): this host cannot say, and the
  // route answers NOT_FOUND, as a Hub that predates it does.
  std::function<std::vector<std::string>()> listening_endpoints;
  // How many anonymous locate questions it answers (locate_budget.h). The defaults are for a real Hub; a test that asks many from one address gives larger ones.
  LocateLimits locate_limits;
};

// The "software" that /v2/hello of a Hub made for tests gives (tools/dev_hub.cc). No browser's Hub gives it: the manual QA enrollment edits a library only on a Hub that says this (or one on this computer).
inline constexpr char kTestHubSoftware[] = "Crescent dev Hub";

class HubServer {
 public:
  // `desktop` is the device that hosts this Hub (its key is the Hub key). `software` is shown in /v2/hello. `hands_over`: desktop.h, DesktopHub::Config.
  HubServer(const Crypto* crypto, PersistentHub* hub, DeviceCore* desktop, std::string software, HubServerEvents events = {}, bool hands_over = true);

  HttpResponse Handle(const HttpRequest& request, int64_t now_ms, bool continuation = false);

  // ---- the desktop's own actions ----
  // Sends the desktop's outbox to its Hub, applies the journal to its tree and acknowledges it. Returns {"ok":true,"applied":n,"sent":n,"caughtUp":bool,
  // "complete":bool} and "blocked":{seq,code} when an entry cannot be read (the replica stops there; the membership chain is still brought up to the Hub's).
  Json Sync(int64_t now_ms);
  // Finishes what a crash interrupted: re-sends a founding record or membership record the Hub does not have, drops one it will not take, and
  // publishes approvals whose record is journaled. Call it when the desktop starts.
  Json Resume(int64_t now_ms);
  Json NewPairingCode(const Json& routes, int64_t now_ms);
  Json Approve(const std::string& pairing_id, int64_t now_ms);  // journals the new device (after a checkpoint if the epoch needs one)
  Json Deny(const std::string& pairing_id, int64_t now_ms);
  Json CreateRecoveryKit(int64_t now_ms);
  Json Revoke(const std::string& device, int64_t now_ms);
  Json Checkpoint(int64_t now_ms);  // a snapshot of the desktop's state, stored on the Hub
  // Moving the Hub (SPEC 8.9), the Hub's side of the three steps its own person does not see: frozen, make the record, offered.
  // MoveFreeze: the Hub is frozen already (a device called /v2/hub/move/freeze): brings this desktop level with its journal, stores its checkpoint at the head and signs
  // the record that hands the Hub to the device of the move. The state stays "frozen" until MoveOffered. {"ok":true,"record":{...}}.
  Json MoveFreeze(int64_t now_ms);
  // Moving the whole Hub to Crescent Cloud, this computer the source. `destination` is the transport key of Crescent Cloud's hosting generation; the
  // network calls between these steps are the host's. All of them are safe to repeat.
  // Before the preflight: brings this desktop level, stores its checkpoint at the head and makes this computer's intent for the move
  // -> {"ok":true,"intent","membership","checkpoint","files"}. Refused, with nothing to send, while another move has the Hub.
  Json HostingUploadIntent(const std::string& move_id, const Bytes& destination, int64_t now_ms);
  // After the preflight answered ready: fences every write and signs the offer -> {"ok":true,"offer"}. NOT_READY or BAD_HOSTING_TRANSFER when the journal has
  // moved on since the intent: make the intent again.
  Json HostingFreeze(const Json& intent, const Bytes& destination, int64_t now_ms);
  Json HostingComplete(const Json& receipt, const Bytes& destination);  // the vault is Crescent Cloud's: this Hub stays fenced
  Json HostingAbort(const Json& refusal, const Bytes& destination);     // the signed refusal: the Hub serves again

 private:
  struct Route;
  Json SyncCurrent(int64_t now_ms);
  Json SyncMembership(int64_t now_ms);
  Json LearnMembership();
  bool SendOutbox(int* sent, bool* any, int64_t now_ms);
  Json SubmitMembership(const Json& record, int64_t now_ms);
  HttpResponse HandleMove(const HttpRequest& request, const std::string& path, const std::map<std::string, std::string>& query, const std::string& device,
                          const std::string& request_signature, int64_t now_ms);
  Json MoveCannotFollow(const std::string& caller) const;
  void MoveEnded();
  bool DropPreparedMove();  // false: the store could not keep it
  Json NotWholeForUpload();  // null, or the refusal
  HttpResponse HandleLocate(const std::string& nonce, const std::string& peer, int64_t now);
  HttpResponse Respond(int status, const Json& body, const std::string& request_signature, bool sign) const;
  HttpResponse Error(const std::string& code, const std::string& message, const std::string& request_signature, bool sign, const Json* extra = nullptr) const;
  void Log(const std::string& line) const { if (events_.log) events_.log(line); }

  const Crypto* crypto_;
  PersistentHub* hub_;
  DeviceCore* desktop_;
  std::string software_;
  const bool hands_over_;
  HubServerEvents events_;
  LocateBudget locate_budget_;  // how many anonymous locate questions it answers (SPEC 10.7)
};

}  // namespace crescent::sync
