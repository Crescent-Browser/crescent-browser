// Copyright 2026 Crescent Authors. MIT License.
// The driver that moves a whole library between this computer and Crescent Cloud over the network and can be taken up again after any crash (README, "Moving the whole Hub"). It has no
// thread, clock or network of its own: the host gives them and calls Step() again and again, off the UI thread, until the answer says the move is over. Each call does a bounded piece
// of work. Calls must not overlap, and must not overlap with the host's own calls on the Hub or the replica it gave. Nothing here throws.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crescent_sync.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

// The stores a Hub of this computer lives in.
struct HostingHubStores {
  const crescent_store* device_store = nullptr;
  const crescent_store* hub_store = nullptr;
  BlobStore* blobs = nullptr;
};

// The account's placement as every booking and every cancel of a move name it, read from the answer of POST /api/hub-setup {"action":"lookup"} ({"status":n,"body":{..}}):
// {"relationship" (a UUID), "sequence" (the answer's "moveSeq")}, {"status":0} when nothing answered, or {} when the answer holds no placement.
Json HostingPlacement(const Json& answer);

// The vault's receipts as the accounts service publishes them, oldest first: `page(after)` answers GET /api/hosted-hub/handover?after=<index> ({"status":n,"body":{..}}), whose body
// is {"moves":[receipt, ...],"more"}, a few receipts at a time. All of them, or an empty array when any page cannot be read (404: there are none).
Json HostingReceipts(const std::function<Json(int64_t after)>& page);

// What only the host can do: reach the accounts service, and own the stores. All of it is called from Step, on the thread that calls it. While the account of the move is not the one
// signed in, Accounts and Receipts are never called; the stores are still asked for.
class HostingMoveHost {
 public:
  virtual ~HostingMoveHost() = default;

  // The accounts service's POST /api/hosted-hub/move. `request` is {"action":"prepare"|"commit"|"cancel"|"progress", "moveId", ...}: the fields the driver knows (direction, vault,
  // the pins, the placement, the member's proof, choiceVersion, reason). The host adds only its session and answers {"status":n,"body":{..}} with the service's HTTP status and body
  // as they came, or {"status":0} when nothing answered.
  virtual Json Accounts(const Json& request) = 0;
  // The account's placement, as HostingPlacement() reads it from a fresh lookup. Asked before the first booking of a move and kept with it: a retry repeats it.
  virtual Json Placement() = 0;

  // ---- an upload, this computer's Hub the source ----
  virtual DesktopHub* Hub() = 0;                 // opened and serving
  virtual HostingHubStores HubStores() = 0;      // what Hub() was opened on
  virtual Bytes HubKeyScalar() = 0;              // the key Hub() was opened with
  // An empty store for this computer's replica of the vault at Crescent Cloud: whatever an earlier attempt of this move left in it is thrown away first. Null: the host cannot.
  virtual const crescent_store* EmptyReplicaStore(const std::string& move_id) = 0;
  // The Profiles to keep linked: (local profile directory, the Hub's Profile id).
  virtual std::vector<std::pair<std::string, std::string>> Links() = 0;

  // ---- a move home, this computer the destination ----
  virtual DesktopReplica* Replica() = 0;         // this computer's replica of the vault at Crescent Cloud, opened
  virtual const crescent_store* ReplicaStore() = 0;  // what Replica() was opened on (only read here)
  // Where this computer's Hub goes: `fresh` false is the Hub store it has from before (after an upload), or a new one; `fresh` true is a new one beside an old store that is never
  // touched (it gave a Hub away by a move between computers). Only hub_store and blobs are used. The same move asks for the same stores again after a restart.
  virtual HostingHubStores HomeStores(const std::string& move_id, bool fresh) = 0;
  // An empty store for the new Hub's device rows: whatever an earlier attempt left in it is thrown away first.
  virtual const crescent_store* EmptyDeviceStore(const std::string& move_id) = 0;
  // Seals the new Hub's key, as the host seals the key of any Hub. True only once it is durable.
  virtual bool KeepHubKey(const std::string& move_id, const Bytes& scalar) = 0;
  // The vault's receipts the accounts service published, as HostingReceipts() reads them (a move home after other computers moved the vault). An empty array when it cannot say.
  virtual Json Receipts() = 0;
  // This computer is in the middle of taking over from another computer (SPEC 8.9): the two kinds of move exclude each other.
  virtual bool HubMoveAttempt() = 0;
};

class HostingMove {
 public:
  struct Config {
    const crescent_crypto* crypto = nullptr;   // also where random numbers come from
    const crescent_store* store = nullptr;     // the driver's own durable record, nothing else in it: it must survive whatever stores the move replaces
    std::string realm;                         // "production" or "development": the replica's
    std::string account, installation;         // the signed-in account and this installation, as the accounts service knows them; empty while nobody is signed in
    Transport service;                         // the sync service of `realm`
    std::function<int64_t()> now;              // milliseconds
    std::function<int64_t()> free_bytes;       // free space on the volume of the browser profile; -1 when unknown
    HostingMoveHost* host = nullptr;
    size_t booking_limit = 1 << 20;            // the largest request the accounts service takes
  };

  static constexpr char kSpace[] = "hosting.move";

  // Not thread-safe and not re-entrant: every call from one sequence, none from inside a callback of the driver. When the signed-in account changes, make a new driver.
  explicit HostingMove(Config config);
  ~HostingMove();
  HostingMove(const HostingMove&) = delete;
  HostingMove& operator=(const HostingMove&) = delete;

  // Every answer is the state of the move:
  //   {"ok":true,"state":S,"direction":"upload"|"home"|null,"moveId":..|null,"problem":CODE|null,"nextDelayMs":n,"canCancel":bool,"applied":bool,
  //    "progress":{"files":{"done","total"},"bytes":{"done","total"}}, "needBytes"?,"freeBytes"? (problem "disk"), "kit"?:{"code","file"} (state "kit")}
  // "applied": the vault is at the other place and this computer's stores for it are complete, so the host takes up its new role at once; it keeps the driver and what it was
  // given until "done", which may wait for the two services to hear of it.
  // S: "idle" no move; "starting" booking it; "preparing" the intent, preflight and freeze (upload) or receiving and the intent (home); "copying" the files; "kit" the person must
  // save a new Recovery Kit (KitSaved); "switching" the last step (activate, or pause, install and switch); "checking" the answer to the switch is unknown: nothing changes until the
  // service proves what happened; "finishing" applying it; "cancelling"; "done" the vault is at the other place; "cancelled" it stayed where it was; "failed" it ended and nothing
  // changed (`problem`). "done", "cancelled" and "failed" stay until Clear().
  // CODE: "offline" nothing answered; "unconfirmed" an answer that proves nothing; "disk"; "planEnded"; "deviceLimit"; "storageFull"; "account" the move's account is not the one
  // signed in (below); "realm"; "updateRequired" the record is from a newer version; "store" a store of this computer failed; "files" a file is damaged; "membership" membership
  // work of this computer is waiting; "otherMove" another move of this vault is under way; "notMember" this computer cannot prove it is a member, or was removed from the vault (the
  // move stops by itself); "notFounder" the accounts service cannot tell that this account founded the vault this Hub would upload; "notTarget" the accounts service no longer wants this
  // computer to move; "unavailable" the service refused to book it; "removing" the service is still deleting the copy an earlier move home left there (up to half an hour;
  // the move then goes on by itself); "refused" the service closed it; "timedOut" the pause ran out before the copy was ready; "pinMismatch" the
  // accounts service named another service key than this computer knows; "conflict" the two services disagree (support); "replica" this computer's replica cannot be used.
  //
  // Signed out, or signed in to another account, a move takes no step of its own and nothing is asked of the accounts service. Step still asks the sync service what became of it
  // and applies a proof: a frozen Hub serves again or stays moved, a copy is dropped or opened. Telling the accounts service waits for the move's account (problem "account").
  // Start needs an account; every other call works without one.

  // What the last call found, without doing any work.
  Json Status();
  // A new move: "upload" (this Hub to Crescent Cloud) or "home" (to this computer). `choice_version` goes to the accounts service with an automatic move home (0: none). The
  // answer carries the new "moveId". MOVE_IN_PROGRESS while another move is kept.
  Json Start(const std::string& direction, int64_t choice_version = 0);
  // One bounded piece of work.
  Json Step();
  // The person stops the move. {"ok":false,"error":"TOO_LATE"} once the switch or the activation may have been sent: then only the service's proof ends it. Signed out, the
  // wish is kept and acted on once the account is back (at once when nothing was asked of it yet).
  Json Cancel();
  // The person tries again (after freeing space, say): the wait and the problem are forgotten.
  Json Retry();
  // The person saved the Recovery Kit the "kit" state showed.
  Json KitSaved();
  // Forgets a move that is over ("done", "cancelled" or "failed"). {"ok":false,"error":"NOT_READY"} while it is not.
  Json Clear();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace crescent::sync
