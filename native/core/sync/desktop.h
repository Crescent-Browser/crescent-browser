// Copyright 2026 Crescent Authors. MIT License.
// The desktop's whole half of sync in one object (issues #66-#68): the device core, the Hub's journal and the request handler, opened on the host's crypto and
// stores, with the actions the person's surfaces need as JSON in, JSON out. No sockets, threads or files: the browser serves Handle from Chromium's network stack and
// calls Call from its UI, the headless dev Hub from a terminal. Calls must not overlap (the host serializes them on one thread); nothing here throws.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/core.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/entry_rows.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/hub_server.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

// The devices that can still write, in the order they joined, from a verified chain's records: [{"device","role"}], role "founder" (the vault's first device), "member" or "recovery" (a
// Recovery Kit's key); a device a member.revoke named is not in it. DesktopHub and DesktopReplica both answer "status" with it as `members`.
Json ActiveMembers(const std::vector<Json>& chain_records);

class DesktopHub {
 public:
  struct Config {
    const crescent_crypto* crypto = nullptr;        // outlives the object
    const crescent_store* device_store = nullptr;   // the device core's state: the replicated tree, the vault keys, the outbox
    const crescent_store* hub_store = nullptr;      // the Hub's journal, membership chain and snapshot (ciphertext and public keys only)
    BlobStore* blobs = nullptr;                     // the Hub's files (SPEC 8.8; sealed, outlives the object); without them the file calls answer UNAVAILABLE
    std::string software = "Crescent Browser";      // shown in /v2/hello
    std::function<int64_t()> now;                   // milliseconds; the system clock when empty
    HubServerEvents events;                         // the person's pairing prompt, changes that arrived, a log line
  };
  explicit DesktopHub(Config config);
  ~DesktopHub();
  DesktopHub(const DesktopHub&) = delete;
  DesktopHub& operator=(const DesktopHub&) = delete;

  // Gives the device its key and opens the vault, or founds one when the stores are new. `scalar` is the device's P-256 private key (32 bytes), which the host
  // keeps safe; a scalar the stores were not made with is refused (KEY_MISMATCH), never replaced. Returns
  //   {"ok":true,"state":"founded","kit":"<Recovery Kit code>"}  a new vault: show the Kit once, then call confirmKit,
  //   {"ok":true,"state":"opened","resume":{...}}                 a vault from an earlier run, with whatever a crash interrupted finished; "kit" is there too
  //                                                                when the person has not confirmed the Kit yet, or a crash kept the vault from getting one (it is made),
  // or {"ok":false,"error":CODE}; HUB_MISMATCH when the Hub's journal does not hold this device's vault, is older than the device's cursor, or does not know a member (hub.sqlite was lost, replaced or restored from an older backup), checked before anything is
  // resumed; STORES_INCONSISTENT when one store holds a vault's data and the other does not, so founding would overwrite it (nothing is written); RESUME_FAILED when the work a crash
  // left, or the journal's catching up, cannot be finished now (the Hub's store refuses): it is kept and Open can be tried again. A failed Open leaves
  // the object closed and the stores as they were. Call it once, before anything else.
  Json Open(const Bytes& scalar);
  std::string OpenText(const Bytes& scalar);  // the same as JSON text, for a host that cannot unwind
  bool opened() const { return opened_; }
  // Whether `scalar` is a P-256 private key Open accepts: 32 bytes, from 1 to one less than the order of the group. A host that makes the key draws until this holds.
  static bool ValidScalar(const Bytes& scalar);

  // The Hub's request handler for the listener (transport v2, SPEC 10). Never throws: a failure is a 500 answer.
  HttpResponse Handle(const HttpRequest& request, bool continuation);

  // The desktop's own actions. `action`, and `args` (an object, or null):
  //   "status"      -> {"ok":true,"core":{..},"pendingMembership":{..},"members":[{"device","role"}..],"device","vault"}
  //   "pairingCode" {"routes":[{"k":"ip","host","port"}..]} -> {"ok":true,"url":"crescent-pair://v2?d=..",..}
  //   "approve"     {"pairingId"} / "deny" {"pairingId"}
  //   "cancelPairing"  ends the code that is showing: a phone that has it is refused, a request nobody decided is dropped
  //   "revoke"      {"device"}                      the device's id, or a prefix of it that names one other active device
  //   "command"     {"command":{"actor","ops"..}}   a change of the desktop's tree: through the core, then to the Hub. With "foldersHold":[ids], a condition of the one
  //                                                 who asks (not part of the command): CHANGED, and nothing done, when a folder it trashes holds anything else
  //   "tree"        {"parent"?}                     the children of a node, or the whole view when none is named, with "evidence": {"hidden","purged","closed"} (removals.h: what the confirmed state shows of removals)
  //   "confirmedTree" -> the same state without this computer's own commands still waiting (RepairRemovals reads it)
  //   "themeRecords" -> {"ok":true,"records":{"theme.<id>":..,"theme.<id>:<i>":..},"seqs":{"<id>":n},"queued":[..],"stateBytes":n,"stateBudget":n}: the view's theme records alone
  //                     (theme_sync.h ThemeRecordsAnswer, SPEC 6.11). NOT_READY while there is no whole state to read.
  //   "configRecords" {"vault"?} -> {"ok":true,"records":{"dev.<device>":..},"seqs":{"<device>":n},"queued":[..],"stateBytes":n,"stateBudget":n}: the view's computer records alone
  //                     (dev_record.h DevRecordsAnswer, SPEC 6.14), in the shape of themeRecords. NOT_READY as themeRecords; WRONG_VAULT for a `vault` that is not this one.
  //   "entryRecords" {"vault"?} the rows of entry sync (entry_rows.h EntryRecordsAnswer): the confirmed ones, with what is kept beside the state. NOT_READY and WRONG_VAULT as configRecords.
  //   "entryCommand" (entry_rows.h EntryCommandArguments) one entry row, made only when this desktop is level with its Hub, nothing else waits and the row is still the one that was planned
  //                     over; then sent -> {"ok":true,"state":"confirmed"|"waiting","commandId","deviceSeq"}. "command" refuses entry rows (UNSAFE_OP).
  //   "iconRecords" {"held"?:true} -> {"ok":true,"records":{"icon.<img>":..,"iconpage.<page>":..},"queued":[..],"stateBytes":n,"stateBudget":n[,"held":[<page>..],"whole":true]}: the view's site icon
  //                     records alone (icon_sync.h IconRecordsAnswer, SPEC 6.12); `held` asks for the pages the confirmed state keeps, for the clean-up. NOT_READY as themeRecords.
  //   "devices"     -> {"ok":true,"head":n,"self":"<this device>","devices":[{"device","role","acked":n,"seen":ms}..]}: the active members, how far each has acknowledged the journal
  //                                                 and when it was last in touch (publisher.h: PurgeNow). The members are the Hub's own (the membership records it has journaled, which are
  //                                                 of exactly the `head` it reports), not this computer's replica's: after a failed write to its own store the replica may not have
  //                                                 learnt of a phone that is a member of the Hub, and a list of the replica's under the Hub's head would be a member short.
  //   For PurgeNow (publisher.h). "history", "purge" and "compact" are one call each, so nothing a phone sends comes between their steps; each first brings this desktop and its Hub level (else NOT_SYNCED).
  //   "history"     -> {"ok":true,"head":n,"self":"<this device>","nodes":[{"id","type","parent","held"?}..],"origins":[{"id","profile","parent","pos"}..],"files":[{"id","files":[hash..]}..],"heldFiles":[hash..],"keepFiles":bool}:
  //                                                 the tree (`held`: the device that has an open tab, SPEC 6.10); for each node in the Trash (or under something that is) the Profile and place
  //                                                 the journal last saw it live in, where it can still tell; and the saved pages' files each node names or has named. (Ids are never object keys:
  //                                                 a key ends at 64 characters, an id at 128.) The journal is read from what the reducer itself reports of each command (model.h: ApplyObserver;
  //                                                 never from what the ops say, never by replaying them): a node it made has the place it has there, one it removed (a tab its own device closed with `tab.close` or
  //                                                 `tab.forget` leaves nothing behind: origin and files go with it, and an id used again by a later command starts from nothing; the reducer
  //                                                 refuses to use it again in the same command, REMOVED_IN_COMMAND). `heldFiles`: the hash of every capture's file an open tab has ever had,
  //                                                 kept in the store, never shrinking, surviving compaction and purges: no purge deletes one of them. Its `head` is the Hub's journal head at the call, as "devices" says
  //                                                 it: a host that reads both and finds two heads has to look again. `keepFiles`: true on a Hub that was made by a move (StageFromReplica): no purge it serves deletes a
  //                                                 file, ever (see "purge").
  //   "purge"       {"profile","head","commands":[..],"nodes":[id..],"files":[hash..]}: the commands, only if the journal is still at `head` (else CHANGED, nothing done). The files are
  //                                                 noted first (without any that is in `heldFiles`, read at this head: those are dropped, never noted) and deleted once none of `nodes` is left to name them (a file
  //                                                 that another node names stays; one an open tab has named, at any time up to the deleting, stays for good). A Hub made by a move (`keepFiles`)
  //                                                 notes and deletes none: its purge removes the nodes and waits as ever, with an empty file set. -> {"ok":true,"head":n}
  //   "compact"     {"profile"?,"through"}          (a purge's names its Profile; the host's own schedule names none and is told `pending` 0) deletes noted files again if one could not be, stores a snapshot of the state, keeps what "history" can tell (and its own copy
  //                                                 of that snapshot to read on from), then compacts the journal (SPEC 8.4): {"ok":true,"compactedThrough":n,"pending":n} (`pending`:
  //                                                 that Profile's noted files still there). With the journal compacted to `through` already, or a device in use still to read that
  //                                                 far and the Hub's snapshot reaching it, it writes nothing.
  //   Files (SPEC 6.9, 8.8): a purge deletes the saved pages of the nodes it removes (never an open tab's: see publisher.h PurgeNow), and a compaction deletes no file. The only deletion by time is
  //   "sweepFiles".
  //   "sweepFiles"  -> {"ok":true,"head":n,"stored":n,"named":n,"unnamed":n,"deleted":n,"stuck":n}: the desktop Hub's sweep of the files no node of the tree names (SPEC 8.8). A Hub that keeps no
  //                 files answers {"ok":true,"files":false,...0} at once (nothing to sweep, not an error: checked before anything else). Otherwise MOVING while any move of the Hub is under way (SPEC 8.9),
  //                 and it first brings this desktop and its Hub level (else NOT_SYNCED), reads which hashes the tree names from the Hub's own journal at its head (the way "history" and "purge" do:
  //                 any node's capture, in any container, the Archive and the Trash included; CHANGED if the head moved meanwhile) and which any node named in an entry after the last sweep (so a file
  //                 named and let go between two sweeps is named: the journal head of the last sweep is kept in the store), and gives them to the Hub's own notes of each file (hub.h: BlobNote,
  //                 PlanBlobSweep): a file is deleted when it has been found unnamed by sweeps for kUnusedFileGraceMs (30 days) AND was last put that long ago, both counted as time the Hub observed
  //                 between its sweeps (at most kFileSweepMaxStepMs for each: a clock that jumps shortens nothing). A file first found unnamed is only noted, durably, and a file named again forgets it.
  //                 When what was named after the last sweep cannot be known (the journal had to be read from the Hub's snapshot) every file counts as named once. It covers what a purge never deletes
  //                 (closed open tabs' files, `heldFiles`; every file of a Hub made by a move or read from the Hub's snapshot, `keepFiles`) and leaves a purge's own rules as they are. The host calls it
  //                 once soon after the Hub starts and then about every kFileSweepEverySeconds (publisher.h), only while the Hub serves.
  //   "bonjour"     -> {"ok":true,"txt":{"v","min","max","vh","h"}}  what to advertise as _crescent-hub._tcp (SPEC 10.4)
  //   Moving the Hub (SPEC 8.9; docs/design/hub-switch.md), while a device has asked for it:
  //   "moveStatus"  -> {"ok":true,"move":{..}|null,"frozen":bool,"head":n,"offerMayHaveBeenSent":bool,"hostedHistory":bool,"hosting":""|"HUB_MOVED"|"MOVE_IN_PROGRESS"}: a preparation
  //                 that expired shows as none. With `offerMayHaveBeenSent` only the account service ends the move; with `hostedHistory` no record is signed or offered.
  //   "moveFreeze"  the Hub is frozen (a device called /v2/hub/move/freeze): send this computer's outbox, apply the journal, store the checkpoint at the head and sign the record
  //                 that hands the Hub to that device -> {"ok":true,"record":{..}}. Stays frozen.
  //   "moveOffered" {"moveId","host"?}  the account service took the offer: the move is "offered" (B sees it); `host` is kept for the new Hub
  //   "moveAbort"   {"moveId"}  the move ends and the Hub is whole again (the host does this only once the account service confirmed its cancel, or before the freeze)
  //   "moveDone"    {"moveId"}  the account service says the other computer is the Hub: the record is kept, the Hub stays frozen for good ("moved")
  //   Moving the whole Hub to Crescent Cloud (README), this computer the source; `destination` is the base64 transport key of its hosting generation, and every step is
  //   safe to repeat (hub_server.h):
  //   "hostingStatus" -> {"ok":true,"state":{..}|null,"head":n,"hostedHistory":bool}
  //   "hostingUploadIntent" {"moveId","destination"} -> {"ok":true,"intent","membership","checkpoint","files"}   before the preflight
  //   "hostingFreeze"   {"intent","destination"} -> {"ok":true,"offer"}   after the preflight answered ready: the Hub takes no write from here
  //   "hostingUploadCopy" -> {"ok":true,"offer","membership","checkpoint","files"}   what a frozen Hub's offer commits to, to go on with an upload after a crash
  //   "hostingComplete" {"receipt","destination"}   "hostingAbort" {"refusal","destination"}
  //   While the vault is moving, or has moved, the actions below that are MOVING in a move of the Hub are refused with `hosting`'s code instead.
  //   While a move has frozen the Hub, "pairingCode", "approve", "revoke", "recoveryKit", "command", "entryCommand", "purge" and "compact" are MOVING; "sweepFiles" is MOVING from the moment a move is under way.
  //   "confirmKit"  the person has saved the Recovery Kit shown by Open
  //   "recoveryKit" a new Recovery Kit (the old one stops working)
  //   "checkpoint"  a snapshot of the desktop's state on the Hub, so a new device does not replay the journal
  //   "sync"        the desktop's outbox to the Hub, the journal to its tree
  // Every answer has "ok"; a refusal has "error" and may carry more.
  Json Call(const std::string& action, const Json& args);
  // The same. `still_wanted` (may be empty) is asked by "entryCommand" alone, on this sequence, right before the command is made; false: nothing is made, and the answer is NOT_WANTED.
  Json CallWhile(const std::string& action, const Json& args, const std::function<bool()>& still_wanted);

  // The same, with the arguments and the answer as JSON text: for a host whose own code is not built to unwind (the browser's). Text that is not a JSON object is
  // BAD_ARGS.
  std::string CallText(const std::string& action, const std::string& args_json);
  std::string CallTextWhile(const std::string& action, const std::string& args_json, const std::function<bool()>& still_wanted);

  // Events as JSON text for such a host: `sink(kind, json)` with kind "pairing" ({pairingId,name,platform,checkNumber}: ask the person) or "changed" (the desktop's own tree
  // changed through the journal: {"changed":[ids],"conflicts":[..]}), and `log` lines. Put the result in Config::events.
  // kind "move" ({} when it ended): a device changed the move of the Hub (SPEC 8.9). `label` gives what a device called itself as JSON text {"name","platform"}, or "".
  static HubServerEvents TextEvents(std::function<void(const std::string& kind, const std::string& json)> sink, std::function<void(const std::string& line)> log,
                                    std::function<std::string(const std::string& device)> label = nullptr);

  // Moving the Hub to the computer that has been joined to it (SPEC 8.9, docs/design/hub-switch.md). `replica_store` is that computer's DesktopReplica store (unsealed through
  // its wrapper), `device_store` and `hub_store` are the empty stores of the Hub it is about to be. `bootstrap` is the answer of GET /v2/bootstrap, taken from the old Hub after it
  // froze, and `moves` the records of its status call. Everything is checked before anything is written: the record is the old Hub's (the key this computer pinned), for this
  // computer, the chain is the record's and the snapshot is at the record's `upTo` and this computer's own tree is that snapshot's state exactly (NOT_LEVEL otherwise: nothing
  // written), no command of its own is waiting (UNSENT_CHANGES). It then copies the device's rows (`hubKey` cleared, `hubMoveIndex` set), and seeds the Hub's store (8.6) with the
  // records. A failure after the first write leaves the stores half made: the host throws them away (they were a staged copy). Returns {"ok":true,"scalar":"<base64>","device","head",
  // "index"}; the scalar is the device key, which the host seals as it does for its own Hub. Errors: NOT_READY, UNSENT_CHANGES, NOT_LEVEL, BAD_SNAPSHOT, BAD_HUB_MOVE, NOT_THIS_HUB,
  // STORES_NOT_EMPTY, or the chain's own codes.
  // The new Hub is marked `keepFiles` (desktop.history, written with the rest in the one transaction): it never knew which files earlier, now closed open tabs named, so no purge it serves
  // deletes a file, for good, through later moves as well (known limit: after a Hub move, deleted Profiles' saved pages stay on the Hub).
  static Json StageFromReplica(const crescent_crypto* crypto, const crescent_store* replica_store, const crescent_store* device_store, const crescent_store* hub_store,
                               const Json& bootstrap, const std::vector<Json>& moves, int64_t now);

  // A move home from Crescent Cloud: `hub_store` holds the vault Crescent Cloud sent (Hub::HostingReady installed it; it may be open already), and
  // `device_store`, empty, becomes the Hub device's, from `replica_store`, this computer's hosted replica (only read, unsealed through its wrapper). The replica must
  // be level with what was installed: the same chain, the same head and a tree that is the checkpoint's (NOT_LEVEL). Edits it has not sent go along in its outbox.
  // Returns {"ok":true,"scalar":"<base64>","device","head"}; errors: NOT_READY, NOT_LEVEL, BAD_SNAPSHOT, STORES_NOT_EMPTY. Like a Hub made by a move, the new one
  // is `keepFiles`. A failure leaves `device_store` for the host to throw away; `hub_store` is never written.
  static Json StageFromHosted(const crescent_crypto* crypto, const crescent_store* replica_store, const crescent_store* device_store, const crescent_store* hub_store);
  // Whether a store (a Hub's, or a replica's unsealed through its wrapper) shows that its vault has been on Crescent Cloud -> {"ok":true,"hosted":bool,"vault":id or "",
  // "hubVault":bool,"hosting":bool}. "vault" is the vault the store is of; "hubVault": a Hub store that holds one; "hosting": a Hub store that holds the state of a move to or
  // from Crescent Cloud. A computer about to take over from another one asks this of each store it has of the vault, before it copies, before it accepts and when it resumes
  // (SPEC 8.9). A Hub store with no vault but with hosting state or history cannot found a new Hub (Open: STORES_INCONSISTENT): its host sets it aside.
  static Json HostedHistoryOf(const crescent_crypto* crypto, const crescent_store* store);

  // For tests and tools that look inside.
  const DeviceCore* core() const { return core_.get(); }
  PersistentHub* hub() { return hub_.get(); }
  HubServer* server() { return server_.get(); }

 private:
  Json Members() const;
  static Json MembersOf(const std::vector<Json>& records);  // [{"device","role"}..] of the records of a vault's membership chain, as the Hub or this computer's replica has them
  int64_t Now() const;
  Json MakeEntry(const Json& args, const std::function<bool()>& still_wanted);  // the action "entryCommand"
  Json Unopen(Json failure);  // back to not open, so a host can try again; returns `failure`
  bool KitIsRevoked(const Json& kit) const;
  bool DeviceStoreHoldsRows() const;

  Config config_;
  std::unique_ptr<Crypto> crypto_;  // made by Open: a missing or short crypto table is a refusal there, not a throw here
  EntryRows entry_rows_;            // told by core_ of every command, and saved with its cursor, so it is destroyed after it
  std::unique_ptr<DeviceCore> core_;
  std::unique_ptr<PersistentHub> hub_;
  std::unique_ptr<HubServer> server_;
  bool opened_ = false;
};

// The sweep of the files no node names ("sweepFiles" above), for a host that holds the parts itself (the dev Hub): exactly what DesktopHub runs, `device_store` being the device core's store and
// `blobs` the Hub's files (null: none kept). Never throws.
Json SweepFiles(DeviceCore& core, HubServer& server, PersistentHub& hub, BlobStore* blobs, const crescent_store* device_store, int64_t now);

}  // namespace crescent::sync
