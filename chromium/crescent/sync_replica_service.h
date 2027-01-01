// Copyright 2026 Crescent Authors. MIT License.
#ifndef CRESCENT_SYNC_REPLICA_SERVICE_H_
#define CRESCENT_SYNC_REPLICA_SERVICE_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted_delete_on_sequence.h"
#include "base/memory/scoped_refptr.h"
#include "base/time/time.h"
#include "url/gurl.h"
#include <native/core/sync/crescent_sync.h>
#include <native/core/sync/hub_server.h>

namespace base {
class SequencedTaskRunner;
template <class T>
class DeleteHelper;
}
namespace network {
class SharedURLLoaderFactory;
}

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {
namespace sync {
class DesktopReplica;
struct HostedWatchRequest;
}

// The spaces of a replica's store that are sealed: the core's that hold secrets and the desktop client's own.
std::vector<std::string> ReplicaSealedSpaces();

// The open replica's own parts, lent to the move to Crescent Cloud (hosted_move.h).
struct LentReplica {
  raw_ptr<sync::DesktopReplica> replica;
  raw_ptr<const crescent_crypto> crypto;  // the provider that holds the replica's key handles
  raw_ptr<const crescent_store> store;    // what it was opened on
  uint64_t serial = 0;                    // a replica opened again is another one, with other handles
};

// Where a hosted replica (Crescent Cloud) sends its requests. Made on the UI sequence, which owns the loader factory: the replica's worker only posts
// there, and the factory is released there too.
class HostedNetwork : public base::RefCountedDeleteOnSequence<HostedNetwork> {
 public:
  HostedNetwork(scoped_refptr<base::SequencedTaskRunner> runner,
                scoped_refptr<network::SharedURLLoaderFactory> factory, GURL origin, std::string realm);
  // One that asks for the factory at every request, for a network that may go away and come back (a Profile's).
  using FactoryGetter = base::RepeatingCallback<scoped_refptr<network::SharedURLLoaderFactory>()>;
  HostedNetwork(scoped_refptr<base::SequencedTaskRunner> runner, FactoryGetter getter, GURL origin, std::string realm);

  using base::RefCountedDeleteOnSequence<HostedNetwork>::owning_task_runner;
  // On owning_task_runner() only. Null when there is no network to use (the browser is quitting).
  scoped_refptr<network::SharedURLLoaderFactory> factory() const;
  const GURL& origin() const { return origin_; }
  // "production" or "development": sealed state made for one never opens for the other.
  const std::string& realm() const { return realm_; }

 private:
  friend class base::RefCountedDeleteOnSequence<HostedNetwork>;
  friend class base::DeleteHelper<HostedNetwork>;
  ~HostedNetwork();

  const scoped_refptr<network::SharedURLLoaderFactory> factory_;
  const FactoryGetter getter_;
  const GURL origin_;
  const std::string realm_;
};

// One signed request of a move to the vault routes of Crescent Cloud, over the transport a hosted replica uses, blocking (a worker). `gave_up` is asked every 100 ms. Status 0: nothing answered.
sync::HttpResponse SendMoveRequest(scoped_refptr<HostedNetwork> network, std::shared_ptr<std::atomic<bool>> cancelled, base::TimeDelta budget,
                                   const std::function<bool()>& gave_up, const sync::HttpRequest& request);

// Joining-side storage and transport for a single Chrome worker sequence.
// The owner sets cancelled from the UI sequence before disconnect or quit.
class SyncReplicaService {
 public:
  SyncReplicaService(base::FilePath directory,
                     scoped_refptr<const os_crypt_async::Encryptor> encryptor,
                     std::shared_ptr<std::atomic<bool>> cancelled,
                     scoped_refptr<HostedNetwork> hosted = {},
                     // For a test run of two browsers on one computer only (desktop_sync_join.cc): the Hub it joins listens on 127.0.0.1, and nothing else is asked.
                     bool loopback_hub = false,
                     // Set from the UI sequence when this computer starts to sign out: from then on only its own open-tab commands are sent (DesktopReplica::Config::publish_held).
                     std::shared_ptr<std::atomic<bool>> publish_held = {},
                     // The manual QA enrollment (DesktopReplica::Config::ask_test_hub).
                     bool ask_test_hub = false);
  ~SyncReplicaService();

  std::string Open();
  std::string Pair(const std::string& code, const std::string& name);
  std::string CheckApproval();
  std::string Hosted(const std::string& action, const std::string& arguments);
  std::string CancelPairing(bool expired_only);
  std::string Sync();
  std::string VerifyRoute(const std::string& host, int port);
  // A Bonjour candidate for the Hub's new address (issue #377): hello must name the pinned Hub key and the Hub must sign an answer, and only then it becomes the first route and is saved
  // (DesktopReplica::AdoptRoute). The proof is anonymous and first: the Hub signs a fresh challenge together with the addresses it listens on, and the candidate must be one of them (SPEC 10.7). Errors:
  // NO_PRIVATE_ROUTE, NO_ANSWER, NOT_THIS_HUB, NOT_THIS_ADDRESS (a relay in front of the Hub), HUB_TOO_OLD (a Hub without the proof: not adopted by itself), CANCELLED (`guard` said no), NOT_READY. `interface_index` (0: any) is the interface the candidate was found on: the proof and the first signed call leave by it only.
  std::string AdoptRoute(const std::string& host, int port, uint32_t interface_index = 0, const std::function<bool(const std::function<void()>&)>& guard = {});
  // The optional second route (a VPN address the Hub's owner chose): checked like VerifyRoute but kept beside the first, never in its place.
  std::string VerifyVpnRoute(const std::string& host, int port);
  std::string ClearVpnRoute();
  std::string BindQaProfile(const std::string& local_profile,
                            const std::string& remote_profile);
  std::string ConfirmQaProjection(const std::string& local_profile,
                                  int64_t cursor);
  std::string CaptureQaPin(const std::string& local_profile,
                           const std::string& event_id);
  std::string Status() const;

  // ---- Mac to Mac sync (mac_sync.h): all on the replica's worker sequence, like everything here ----
  // The Hub's journal pulled and applied, nothing pushed ({ok, complete, applied} or {ok:false, error}); loops while the budget runs out (up to `calls` calls of a bounded pass each).
  std::string Pull(int calls);
  // A long poll of at most `wait_seconds` (1..3): {ok, changed} as soon as the Hub's journal has something this Mac has not pulled, else after the wait. It holds this sequence for that long,
  // so a send queued behind it waits at most that long. Pulls and sends nothing.
  std::string Watch(int wait_seconds);
  // A signed upgrade request for the hosted socket, or null when this replica is not a joined hosted one.
  std::unique_ptr<sync::HostedWatchRequest> PrepareHostedWatch();
  // The same HubCall facade the Hub Mac's publisher uses (DesktopReplica::CallText): status, tree, command, sync. "sync" and "command" have the longer pass.
  std::string CallText(const std::string& action, const std::string& args_json);
  std::string LinkProfile(const std::string& local_folder, const std::string& remote_profile);
  std::string UnlinkProfile(const std::string& local_folder);
  std::string LinkNoted(const std::string& remote_profile);  // (DesktopReplica::LinkNoted)
  // {ok, present, profile, name}: what the Hub Mac recorded about itself (hub.mac); {ok, links:[{local, remote, mark?}]}.
  std::string HubMac() const;
  std::string Links() const;
  const base::FilePath& directory() const { return directory_; }

  // ---- Moving the Hub to this computer (issue #274; docs/design/hub-switch.md, hub_move.cc): on the replica's worker sequence, like everything here ----
  // One signed call to the Hub this computer follows, as DesktopReplica::HubCall: {"status":n,"body":{..}}, or status 0 with "error":"UNAVAILABLE". `body_json` is "" for a GET.
  std::string HubCall(const std::string& method, const std::string& target, const std::string& body_json);
  // The Hub this computer is about to be, made in `staged` (an empty or new folder): device.sqlite and hub.sqlite from this replica's stores and the checkpoint the old Hub made when it froze
  // (GET /v2/bootstrap, fetched here), with the device key sealed as a Hub's own key is (sync_hub_keys.h). `moves_json` is the array of hub.move records the old Hub offered.
  // {"ok":true,"device","head","index"} or {"ok":false,"error"} (NOT_LEVEL, BAD_SNAPSHOT, BAD_HUB_MOVE, UNSENT_CHANGES, ...). Nothing in the answer is secret. On a refusal the caller deletes `staged`.
  std::string StageHub(const base::FilePath& staged, const std::string& moves_json);
  // Whether anything this computer has of the vault shows it has been on Crescent Cloud, when it is never handed over between computers: the replica's own store, and the Hub stores
  // (hub.sqlite) of `hub_folders`, which no Hub may be serving. {"ok":true,"hosted":bool} or {"ok":false,"error"}.
  std::string HostedHistory(const std::vector<base::FilePath>& hub_folders) const;

  // ---- Moving the Hub to or from Crescent Cloud (hosted_move.h) ----
  // Opens the replica if it is not open (never making a new one: replica.sqlite must be there) and runs `use` with its parts, on this sequence, with `budget` for its network requests.
  // False, without running `use`, when there is none to open.
  bool Lend(base::TimeDelta budget, base::FunctionRef<void(const LentReplica&)> use);

 private:
  struct State;
  base::FilePath directory_;
  scoped_refptr<const os_crypt_async::Encryptor> encryptor_;
  std::shared_ptr<std::atomic<bool>> cancelled_;
  const scoped_refptr<HostedNetwork> hosted_;
  const bool loopback_hub_;
  const std::shared_ptr<std::atomic<bool>> publish_held_;
  const bool ask_test_hub_;
  std::unique_ptr<State> state_;
};

// The old Hub's side of the move (docs/design/hub-switch.md): the Hub in `hub_dir` (which must not be running) becomes a joined computer's pairing in `client_dir` (a new folder: its
// replica.sqlite). Its own device key is read from the Hub's device store and written, sealed, into the replica's store; it follows the Hub whose key `move_json` (the hub.move record this Hub
// signed) names, at `host`:`port`, with one link per entry of `links_json` ([{"local":folder,"remote":Hub Profile id}]). {"ok":true} or {"ok":false,"error"}. Blocking: a worker sequence only.
// `allow_loopback`: a test run's two browsers on one computer (sync_qa_run.h: SyncQaLoopbackMove).
std::string StageReplicaFromHub(const base::FilePath& hub_dir, const base::FilePath& client_dir, scoped_refptr<const os_crypt_async::Encryptor> encryptor, const std::string& move_json,
                                const std::string& host, int port, const std::string& links_json, bool allow_loopback);

// The Profile folders the pairing in `client_dir` names as linked, read from its replica.sqlite without opening the pairing: none when it has no replica, nullopt when it has
// one that cannot be read (no key, or another connection holds it). Blocking: the replica's sequence only.
std::optional<std::vector<std::string>> SavedLinkFoldersAt(const base::FilePath& client_dir, scoped_refptr<const os_crypt_async::Encryptor> encryptor);

// Asks the address what a Hub's unauthenticated /v2/hello says (over the same bounded transport a joining Mac syncs with): the public key of the Hub that answered, "" when
// something answered that is not a Hub, nullopt when nothing did (or `host` is not a private IPv4 address). Blocking: a worker sequence only. With `loopback_only`, only
// 127.0.0.1 is asked (the Hub on this Mac, to compare with what its VPN address answers).
std::optional<std::string> HubKeyAt(const std::string& host, int port, bool loopback_only);

}  // namespace crescent

#endif  // CRESCENT_SYNC_REPLICA_SERVICE_H_
