// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <set>
#include <string_view>
#include <vector>

#include "native/core/sync/hub_client.h"
#include "native/core/sync/publisher.h"
#include "native/core/sync/sweep_report.h"

namespace crescent::sync {

// A route is a directly connected IPv4 literal. The Hub key and vault
// identify the relationship independently of this address.
struct DesktopHubRoute {
  std::array<uint8_t, 4> address;
  uint16_t port;
  // Only for a candidate found on one network interface (a Bonjour look, SPEC 10.7): the system's index of the interface the address was seen on, or 0 for any. The transport sends every connection to
  // this route out of that interface and nowhere else, so that an address that exists on two overlapping networks (a VPN's and the LAN's) is asked where it was found. Never saved: Parse makes 0, and
  // a route that has been adopted is a plain address again. Not part of what makes two routes the same.
  uint32_t interface_index = 0;
  bool operator==(const DesktopHubRoute& other) const { return address == other.address && port == other.port; }

  static std::optional<DesktopHubRoute> Parse(std::string_view host, int64_t port,
                                              bool allow_loopback = false);
  std::string Host() const;
};

// One joining desktop on its owner's worker sequence. The owner supplies a
// dedicated, platform-sealed store and a bounded transport. This class has
// no host store, listener, account-link or vault administration actions.
// How a caller of AdoptRoute withdraws: see DesktopReplica::AdoptRoute.
using CommitGuard = std::function<bool(const std::function<void()>& commit)>;

class DesktopReplica {
 public:
  static constexpr char kSealedSpace[] = "desktop.client";
  // In kSealedSpace, for a replica made from a Hub that was moved to Crescent Cloud: {"history":true,"receipt":{..}}. The vault has been on Crescent Cloud.
  static constexpr char kHostingKey[] = "hosting";

  struct Config {
    const crescent_crypto* crypto = nullptr;
    const crescent_store* store = nullptr;
    std::function<HttpResponse(const DesktopHubRoute&, const HttpRequest&)> transport;
    std::function<int64_t()> now;
    bool allow_loopback = false;
    // The manual QA enrollment: ask the Hub at pairing whether it is a test Hub (hub_server.h: kTestHubSoftware). Status() then says "testHub".
    bool ask_test_hub = false;
    Transport hosted_transport{};
    // Which service a hosted replica belongs to ("production", "development"): kept in the sealed state, and state made for one
    // never opens for the other.
    std::string hosted_realm{};
    // Sealed files this computer holds, if it holds any (not owned; it outlives the replica): the sweep's round puts back one the service has lost (SPEC 8.8).
    BlobStore* files = nullptr;
    // True while this computer signs out (asked before every command goes, so a send already under way stops too): only commands that are nothing but its own open-tab and label ops
    // are sent; anything else stays queued and the send answers SIGNING_OUT.
    std::function<bool()> publish_held{};
  };

  explicit DesktopReplica(Config config);
  ~DesktopReplica();
  DesktopReplica(const DesktopReplica&) = delete;
  DesktopReplica& operator=(const DesktopReplica&) = delete;

  // Open existing state, or report an idle client. A failed Open pauses this
  // instance. Storage failures never manufacture a new relationship.
  Json Open();
  Json Status() const;
  Json PairStart(const std::string& code, const std::string& name);
  Json PairPoll();
  // The hosted service's actions. Two are this computer's half of a move home (README, "Moving the whole Hub to Crescent Cloud and back"), which the Hub store cannot do:
  // `held` -> {ok, membership, head}: the chain and the journal position this replica holds, for Hub::HostingReceive.
  // `homeIntent {moveId, previous:{index,hash}, files:[{hash,bytes}]}` -> {ok, intent, membership, checkpoint}: pulls to the head, stores a checkpoint there
  // and signs this member's consent to the move from the service to this computer. `previous` is where the vault's receipt chain stands: the receipt it last
  // moved by (its index and HostingTransferHash), or {index:0, hash: 64 zeros} for a vault made at the service that never moved. The host keeps the answer: a
  // second call signs over another checkpoint. NOT_READY when this computer is not a member that is level with the vault, or membership work waits.
  //   `repairKit` -> {ok, needed, kit?:{code,file}}: a move home needs an active Recovery Kit, and a vault without one (the plan may have ended) gets it here, from
  //   the member the accounts service booked: the checkpoint first, then the Kit's record. Safe to repeat: the same Kit is shown until `confirmRepairKit`.
  //   `confirmRepairKit` -> {ok}: the person saved the Kit.
  // `setup {local, profile, name}` -> {ok}: the founder's vault gets its Recovery Kit and the Profile is linked. The Kit does not stop it: its code stays sealed here
  //   (status `hostedKitWaiting`) until the person asks for it, `recoveryKit` -> {ok, kit:{code,file}}, and says they saved it, `confirmKit`. They may never do either.
  // `approve {device, publicKey}` -> {ok, record, membership}: lets another computer of the account in. Any computer of the vault may.
  Json Hosted(const std::string& action, const Json& arguments);
  // For a computer that follows the Hub, after the whole Hub moved (README, "Moving the whole Hub to Crescent Cloud and back"): `receipts` are the vault's, oldest first,
  // and `membership` the chain under them, both arrays; an empty `membership` stands for the chain this computer knows. `realm` names the hosted service, used when the vault went there; `host` and `port` are where the computer that took it was found on the
  // local network, used when it went to one. Only receipts that verify from the pinned key move it, with the relationship, in one transaction
  // (DeviceCore::AcceptHostingMove); the commands waiting stay queued. -> {ok, moved, to?:"cloud"|"computer", hubPublicKey?, index?}. NO_PRIVATE_ROUTE: it went to a
  // computer and no usable address was given; nothing changed. When `moved`, this object is finished: open a new one, configured for the new place.
  Json FollowHosting(const Json& receipts, const Json& membership, const std::string& realm, const std::string& host, int64_t port);
  // For when that chain is too short (devices were added before the move that this computer never saw): the chain of the place the last receipt names, as its
  // GET /v2/handover gives it to this member. `send` reaches that place; `hosted` says it is the hosted service, whose paths carry the vault. -> {ok, membership},
  // which FollowHosting takes only if it extends the known chain and the receipts fit it. A computer removed before the move is refused there (DEVICE_REVOKED) and can
  // verify no chain; given the `receipts`, the refusal is kept as the removal when the key they lead to from the pinned one signed it, and is UNAVAILABLE when not.
  Json ChainAt(const Transport& send, bool hosted, const Json& receipts = Json::MakeArray());
  // What a move home does with this computer's key, which lives only here (hosting_move.h): `use` gets the key's handle and public half, never the private scalar,
  // and this device's id; the handle is good only while the call lasts and is not the caller's to release
  // (a DeviceCore given it would release it). NOT_READY unless this is a member of a hosted vault.
  Json WithDeviceKey(const std::function<Json(const KeyPair& key, const std::string& device)>& use);
  // The same, also after this computer was removed from the vault, for what only ends a move it began: asking the outcome, acknowledging, dropping or opening the
  // copy. The service and the Hub check each of those themselves. Nothing new is ever signed with it.
  Json WithMoveKey(const std::function<Json(const KeyPair& key, const std::string& device)>& use);
  // The vault's files at the hosted service: {"ok":true,"blobs":[{hash,bytes}..]} (every one, sorted by hash), and one of them, checked against its hash.
  Json HostedFiles();
  Json HostedFile(const std::string& hash, Bytes* sealed);
  // Abandons only a local, not-yet-enrolled attempt. It cannot revoke or
  // dismiss a request the previous Hub already received.
  Json CancelPairing(bool expired_only = false);
  Json Sync();
  // Pulls and applies the Hub's journal and pushes nothing (a joined Mac sends only right after a pull that reached the Hub, docs/design/mac-to-mac-sync.md 4.1). {ok, complete, applied};
  // `complete` false: the budget ran out before the Hub's head, call again.
  Json SyncPull();
  // A long poll (hub_client.h: Watch): returns {ok, changed} when something arrives in the Hub's journal, or after at most `wait_seconds` (1..3) with nothing. Pulls nothing, pushes nothing.
  Json Watch(int wait_seconds);
  std::optional<HostedWatchRequest> PrepareHostedWatch();
  Json ReplaceRoute(std::string_view host, int64_t port);
  // The Hub's address changed (a lease, a cable pulled, another network) and a discovery on the local network (Bonjour) found something there: keeps it as the first route only when it proves
  // to be THIS device's Hub. The proof is VerifyVpnRoute's, and then ReplaceRoute's: hello names the Hub key this device pinned, and the Hub signs an answer to this device's own request. A name
  // or a TXT record proves nothing (both can be copied), and another Hub, or anything that is not one, is never adopted. The route is saved (the next launch starts from it); the second (VPN) route is
  // left as it is. Errors: NO_PRIVATE_ROUTE (not a private IPv4 address), NO_ANSWER (nothing, or nothing speaking this protocol, there), NOT_THIS_HUB (another Hub, or an answer the pinned key did not
  // sign), NOT_READY (not joined yet).
  // The proof is SPEC 10.7's, before anything of this device is sent: an anonymous challenge (a fresh nonce) the pinned Hub key must sign together with the endpoints the Hub listens on, one of
  // which must be this very address, and a fresh time. Extra errors: NOT_THIS_ADDRESS (the Hub signed, and this address is not one it lists: a relay in front of it), HUB_TOO_OLD (a Hub of this
  // vault that does not have the route yet: never adopted by itself; a typed address still goes through ReplaceRoute).
  // `interface_index` (0: any) is the interface the candidate was found on: the proof and the first signed call are sent out of it only (DesktopHubRoute::interface_index); the route that is kept is the plain address.
  // `guard` (optional, called on the calling thread) lets the caller withdraw, and makes the withdrawal atomic with the commit: guard({}) only asks whether the look is still wanted (after the proof); guard(commit) runs
  // `commit`, the one step that saves the route, only while it is still wanted, with nothing able to withdraw in between, and returns whether it ran. A withdrawal answers CANCELLED having changed nothing.
  Json AdoptRoute(std::string_view host, int64_t port, uint32_t interface_index = 0, const CommitGuard& guard = {});
  // A second, optional route to the same Hub: a private VPN address its owner chose (kHubVpnKey, below). Sync tries the first route and, when
  // nothing answers there, this one, and the other way round after that. It adds no trust: an answer counts only when the Hub key this device
  // pinned at pairing signed it, on either route (HubClient), and the check below is the very call ReplaceRoute makes. Errors: NO_PRIVATE_ROUTE
  // (not a private IPv4 address), NO_ANSWER (nothing, or nothing speaking this protocol, at the address), NOT_THIS_HUB (a Crescent Hub, but
  // another one, or an answer the pinned key did not sign), NOT_READY. The first route is left as it is.
  Json VerifyVpnRoute(std::string_view host, int64_t port);
  // Forgets the second route (the Hub's owner turned the VPN route off, or the person did on this Mac).
  Json ClearVpnRoute();
  // What the Hub's owner recorded about its VPN route, from the vault's own `settings` collection (end to end encrypted, like everything the
  // vault holds; the account service never sees it): {ok, present, provider, host}. Absent until this device has synced it.
  Json HubVpnRecord() const;
  // The `settings` collection key the Hub writes it under.
  static constexpr char kHubVpnKey[] = "hub.vpn";
  // What the Hub's owner recorded about itself, from the vault's own `settings` collection (end to end encrypted): {ok, present, profile, name}. `profile` is the id of the Profile
  // that hosts the Hub (the one a joined Mac's signed-in Profile is linked to), `name` the computer's name. Absent until this device has synced it, and for a Hub Mac whose build
  // does not write it: the joined Mac then does not link and says so.
  Json HubMacRecord() const;
  static constexpr char kHubMacKey[] = "hub.mac";

  // ---- Linked Profiles (Mac to Mac sync) ----
  // A link joins one local Profile (its folder name here, opaque to the core) to one Hub Profile (its node id). Only linked Profiles are ever read or written by the
  // joined Mac's sync: the push guard below refuses a command that touches anything else. The Hub's Profile id is also the local Profile's `crescent.profile_id`, so both
  // Macs name every node the same way (the host sets it); this class only keeps the pairing.
  // `mark`: the Profile was put in the library here as a new one (HostedAddProfile), with this mark of its lists (publisher.h: ProfileStamp); kept with the link until the record has it (LinkNoted).
  struct Link {
    std::string local, remote, mark = {};
    bool operator==(const Link&) const = default;
  };
  std::vector<Link> LinkedProfiles() const;
  // The links a saved pairing holds, read from its store (the host's sealed table) without opening the pairing: none when it holds no pairing. A host asks before it knows
  // which account may use a Profile. Throws ProtocolError when the store cannot be read, which is never the same as no links.
  static std::vector<Link> SavedLinks(const crescent_store* table);
  // Idempotent for the same pair. Errors: NOT_READY, BAD_LINK, PROFILE_MISSING (the Hub has no live Profile with that id), ALREADY_LINKED (either side is in another link).
  Json LinkProfile(const std::string& local_profile, const std::string& remote_profile, const std::string& mark = std::string());
  Json LinkNoted(const std::string& remote_profile);  // the record has the entry of this new Profile, with its mark
  // Errors: NOT_READY, NOT_LINKED, UNSENT_CHANGES (commands wait in the outbox: send them first, or they would be refused once the link is gone).
  Json UnlinkProfile(const std::string& local_profile);
  // ---- Moving the Hub (SPEC 8.9, docs/design/hub-switch.md) ----
  // A signed call to the Hub this computer follows, for the move: {"status":n,"body":{..}} as HubClient::Call, status 0 and "error":"UNAVAILABLE" when nothing signed by the pinned
  // Hub answered. `body_json` is "" for a GET. NOT_READY when this computer is not joined.
  Json HubCall(const std::string& method, const std::string& target, const std::string& body_json);
  // Copies the Hub's saved-page files this computer lacks into `into`, each checked against its hash, at most `max` files in this call: {"ok":true,"total":n,"have":n,"complete":bool}.
  Json CopyHubFiles(BlobStore* into, int max);
  // The old Hub's side of the move, after the account service said another computer is the Hub: stages THIS computer's Hub stores as a joined computer's (`device_store` holds the
  // Hub's device rows, `replica_store` is empty and becomes the DesktopReplica store). Needs an outbox and a pending list that are empty (UNSENT_CHANGES), no membership work
  // (PENDING_MEMBERSHIP), the record signed by this device for the new Hub (BAD_HUB_MOVE), and `scalar`, this device's key, the one the stores were made with (KEY_MISMATCH).
  // The relationship it writes: the new Hub's key and first route, `enrolled`, one link per Profile. Returns {"ok":true}. A failure leaves `replica_store` for the host to
  // throw away.
  static Json StageFromHub(const crescent_crypto* crypto, const crescent_store* device_store, const crescent_store* replica_store, const Bytes& scalar, const Json& move_record,
                           const DesktopHubRoute& route, const std::vector<std::pair<std::string, std::string>>& links, int64_t now);
  // After an upload: Crescent Cloud has the vault, and this computer, which was its Hub, stays its member. Stages THIS computer's stores as a hosted
  // replica's: `device_store` and `hub_store` are the Hub's (only read), `replica_store` is empty and becomes the DesktopReplica store. Needs the Hub's receipt of the
  // completed upload (NOT_READY otherwise), no membership work (PENDING_MEMBERSHIP), and `scalar`, this device's key (KEY_MISMATCH). Edits of this computer that the
  // Hub never took go along in its outbox. The relationship it writes: the hosted service `realm` and its key from the receipt, `founder`, one link per Profile.
  // Returns {"ok":true}. A failure leaves `replica_store` for the host to throw away. The host keeps `hub_store`: a move home follows from the receipt in it.
  static Json StageFromUpload(const crescent_crypto* crypto, const crescent_store* device_store, const crescent_store* hub_store, const crescent_store* replica_store,
                              const Bytes& scalar, const std::string& realm, const std::vector<std::pair<std::string, std::string>>& links);

  // The same facade DesktopHub::CallText gives the publisher, with this device's own answers: `status`, `tree` (the view: confirmed state with this device's waiting commands),
  // `themeRecords` (the view's theme records alone, theme_sync.h ThemeRecordsAnswer; NOT_READY until the first bootstrap is done and while blocked), `iconRecords` (the same for site
  // icon records, icon_sync.h IconRecordsAnswer, SPEC 6.12),
  // `command` (queued after the guard below; it does NOT sync, `sync` does) and `sync` (a pull, then the outbox). Any other action is UNKNOWN_ACTION: a joined Mac has no host
  // actions. {ok:false, error, message} for a refusal; NOT_LINKED when a command touches a node outside the linked Profiles, UNSAFE_OP for an op a joined Mac may not make.
  std::string CallText(const std::string& action, const std::string& args_json);

  // The owner explicitly selects a dedicated, empty regular local Profile.
  // Bind to a Hub Profile ID after bootstrap. Matching names have no effect.
  Json BindProfile(const std::string& local_profile, const std::string& remote_profile);
  Json Profiles() const;
  // Exposes a confirmed cursor and only the bound Profile's supported nodes.
  Json ReadProfile(const std::string& local_profile) const;
  // The owner calls this only after applying the confirmed projection durably.
  Json ConfirmProjection(const std::string& local_profile, int64_t cursor);
  // A single pinned-page creation under the bound Profile’s Favorites. The
  // owner gives this event a stable ID and pulses Sync after local capture.
  Json CapturePin(const std::string& local_profile, const std::string& event_id,
                  const std::string& parent, const std::string& url, const std::string& title);

 private:
  static std::vector<Link> LinksIn(const Json& state);
  bool LoadIdentity();
  void ConfigureClient();
  Json HostedPrepare(bool founder);
  Json HostedBind(const Json& grant);
  Json HostedSetup(const Json& profile);
  Json HostedHeld() const;
  Json HostedHomeIntent(const Json& arguments);
  Json HostedRepairKit();
  Json HostedSweep();
  Json HostedApprove(const Json& request);
  Json LetIn(const std::string& device, const Bytes& key);
  bool KitWaiting() const;
  Json MembershipRefused(const Json& answer);
  std::string stopped_;  // what the service refused the outbox with, for Status
  Json HostedAddProfile(const Json& profile);
  Json NewProfilesBut(const std::string& remote) const;
  std::string HostedPrefix() const;
  void SaveRelationship(Json state);
  bool Ready() const;
  bool BoundProfilePresent() const;
  std::string CaptureState(const std::string& id, int64_t device_seq) const;
  // `stops_on_sign_out`: whether the push carries anything of the library, which the hold on publishing keeps back.
  std::string PushRefusal(const HttpRequest& request, bool* stops_on_sign_out = nullptr) const;
  // The general rule for what a linked joined computer may send (commands made through CallText): only node.create, node.move, node.setMeta, node.setContent and node.trash, or,
  // alone in their command, the collection ops that write theme records (theme_sync.h: ThemeOpsAllowed) or site icon puts (icon_sync.h: IconOpsAllowed); never node.purge, another collection op or the Trash of a Profile;
  // every node under a linked Profile. `at_send`: the check made again before the command goes out, against the view
  // as it is then (a node already in the Trash cannot be placed any more, so the node-level checks were made when the command was queued).
  std::string GeneralRefusal(const Json& ops, bool at_send) const;
  std::set<std::string> LinkedRemotes() const;
  std::map<std::string, HubNode> ProfileNodes() const;
  HttpResponse Send(const DesktopHubRoute& route, const HttpRequest& request);
  // The sync client's transport: the preferred route, then the other one when nothing (signed) answered on it.
  HttpResponse SendWithFallback(const HttpRequest& request);
  // The unauthenticated first look at an address (hello): "" when something there says it holds the Hub key this device pinned, else NO_ANSWER or NOT_THIS_HUB.
  Json ReplaceRouteIf(std::string_view host, int64_t port, uint32_t interface_index, const CommitGuard& guard);
  std::string LocateRefusal(const DesktopHubRoute& route);
  std::string HelloRefusal(const DesktopHubRoute& route);
  bool SaysTestHub(const DesktopHubRoute& route, const std::string& hub_key);

  Config config_;
  std::unique_ptr<Crypto> crypto_;
  std::unique_ptr<Store> store_;
  SweepRecord sweep_record_;  // told by core_ of what each entry names (hosted only), so it is destroyed after it
  std::unique_ptr<DeviceCore> core_;
  std::unique_ptr<HubClient> client_;
  Json state_;
  std::optional<DesktopHubRoute> route_;
  std::optional<DesktopHubRoute> vpn_route_;
  bool prefer_vpn_ = false;  // the last request was answered on the VPN route, not the first: it goes first next time
  std::string push_refusal_;
  bool opened_ = false;
};

}  // namespace crescent::sync
