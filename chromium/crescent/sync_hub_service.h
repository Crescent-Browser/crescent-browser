// Copyright 2026 Crescent Authors. MIT License.
// The desktop's Hub, run inside the browser (issues #66, #67, #68): the sync core's DesktopHub on SQLite files in one directory (the Profile's "Crescent Sync"), with
// the vault keys and the device key sealed by OSCrypt, served over Chromium's sockets on a thread of its own. This is the object the Settings page, the pairing screen
// and the tab and pin code talk to; it is not started by anything until they are (it listens only when the person turned device sync on).
//
// Threading: Start and Stop block (disk, a bind): call them from a task that may block, not the UI thread, and from one thread (the owner's; so are running, port,
// last_error and open_result). Everything the core does runs on the service's one thread. Call posts to it and waits: it is safe from any other thread, also while Stop runs
// (the caller then gets NOT_RUNNING), but not from an event callback (those run on the service's thread: post to your own sequence), and its thread must be allowed to block.
#ifndef CRESCENT_SYNC_HUB_SERVICE_H_
#define CRESCENT_SYNC_HUB_SERVICE_H_

#include <stdint.h>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "crescent/sync_bonjour.h"
#include "crescent/sync_http_host.h"
#include "crescent/sync_network.h"
#include <native/core/sync/crescent_sync.h>

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {
namespace sync {
class BlobStore;
class DesktopHub;
}  // namespace sync

// The running Hub's own parts, lent to the move to Crescent Cloud (hosted_move.h), which reads and freezes the very Hub the devices are talking to.
struct LentHub {
  raw_ptr<sync::DesktopHub> hub;
  raw_ptr<const crescent_crypto> crypto;       // the provider that holds the Hub's key handles
  raw_ptr<const crescent_store> device_store;  // sealed
  raw_ptr<const crescent_store> hub_store;
  raw_ptr<sync::BlobStore> blobs;              // null when the Hub keeps no files
  std::vector<uint8_t> scalar;                 // the key the Hub was opened with
};

// The loan of one running Hub. The listener's requests and Call() hold `core()` around every use of the Hub, and so does Use(), so the two never run at once; Stop() ends the loan and waits
// for a Use under way before it closes anything. A new start of the service makes a new loan.
class HubLoan : public base::RefCountedThreadSafe<HubLoan> {
 public:
  HubLoan();

  // Runs `use` while nothing else touches the Hub. False, without running it, once the service is stopping or has stopped. Not re-entrant, and `use` must not call the service (the call
  // would wait for itself).
  bool Use(base::FunctionRef<void(const LentHub&)> use);
  // Only from inside `use`, around a wait on the network or on another sequence: the Hub answers its devices meanwhile.
  void Without(base::FunctionRef<void()> wait);
  // The service is going: a wait of `use` gives up.
  bool stopping() const { return stopping_.load(); }

  // ---- For the service ----
  base::Lock& core() { return core_; }
  void Lend(LentHub parts);  // once the Hub serves
  void Retire();             // no further Use starts, and the waits of one under way give up
  void Close();              // waits for the Use under way, then forgets the parts

 private:
  friend class base::RefCountedThreadSafe<HubLoan>;
  ~HubLoan();

  base::Lock lent_;  // held for the whole of a Use
  base::Lock core_;  // held while the Hub is being used
  std::optional<LentHub> parts_ GUARDED_BY(lent_);
  std::atomic<bool> stopping_{false};
};

struct SyncHubServiceOptions {
  base::FilePath directory;                                  // created owner-only; holds device.sqlite and hub.sqlite
  scoped_refptr<const os_crypt_async::Encryptor> encryptor;  // seals the vault keys and the device key at rest; required
  std::string software = "Crescent Browser";                 // shown in /v2/hello
  bool hands_over = true;                                    // another computer may take this Hub over (desktop.h: DesktopHub::Config)
  std::string bind_address = "0.0.0.0";                      // an IPv4 address of this machine; all of them by default, with peers limited by local_peers_only
  int port = 0;                                              // 0: any
  bool local_peers_only = true;                              // serve only peers on a local network (IsLocalNetworkAddress): the person's own devices, not the internet
  std::string bonjour_name;                                  // advertise _crescent-hub._tcp under this name (the responder renames it if taken); empty: do not
  // Windows: this computer's name. The advertised name then also carries it and a tag of the Hub's own (sync_dns_sd.h: DnsSdName), so that it is this Hub's alone.
  std::string bonjour_computer;
  std::vector<std::string> lan_hosts;                        // the addresses put into pairing codes; empty: this machine's own (LanHosts)
  SyncHttpLimits limits;
  std::function<int64_t()> now;                              // milliseconds; the system clock when empty (tests move it)
  // What a device called itself, as JSON text {"name","platform"} or "" (the Hub's move of the Hub lists the devices that cannot follow it by name; docs/design/hub-switch.md). Called on the service's
  // thread, so it must be safe to call from there.
  std::function<std::string(const std::string& device)> device_label;
};

// What a start that may found a Hub does with its folder before it opens it: closes it, sets aside one that holds only the traces of a move, and closes the one
// that is left. False: nothing is to be opened or made there. Blocks.
[[nodiscard]] bool PrepareHubFolder(const base::FilePath& directory);

class SyncHubService {
 public:
  // `kind` is "pairing" (a phone asks to join: {pairingId,name,platform,checkNumber}), "changed" (the desktop's tree changed through the journal) or "log"; `json` is the
  // payload as text (a log line for "log"). Called on the service's thread.
  using EventSink = std::function<void(const std::string& kind, const std::string& json)>;

  SyncHubService(SyncHubServiceOptions options, EventSink events = EventSink());
  SyncHubService(const SyncHubService&) = delete;
  SyncHubService& operator=(const SyncHubService&) = delete;
  ~SyncHubService();

  // Opens the files, makes or reads the device key, opens or founds the vault, and listens. Returns the port, or -1 and last_error():
  //   STORE_UNAVAILABLE   a file cannot be opened: another process has it, it is damaged, or the disk refuses
  //   SECRETS_UNAVAILABLE the operating system will not seal a key right now (nothing is written)
  //   SECRETS_UNREADABLE  a key that was stored cannot be opened (the OS key changed or is locked, the bytes were altered): nothing is overwritten
  //   KEY_LOST            the vault exists but its device key does not: nothing is replaced, a new key would not open it
  //   HUB_MISMATCH        hub.sqlite does not hold the vault device.sqlite has (it was lost or replaced): nothing is changed
  //   KEY_MISMATCH, FOUND_FAILED, KIT_FAILED, BAD_KEY, INTERNAL   from the core
  //   LISTEN_FAILED       the address or port cannot be bound
  int Start();
  // Opens existing vault stores on this sequence, checks their membership and
  // closes them. Used to verify an interrupted setup without binding a socket.
  std::string InspectExistingStatus();
  // Opens the files of a Hub this computer has stopped being, without a listener, and lends it as a running one is: a move to Crescent Cloud asks it until it is over. Never founds anything.
  // False and last_error() when the files are not there or cannot be opened. Stop() closes it.
  bool OpenForMove();
  // Closes the listener and every connection, then the files. Safe to call twice; Start may be called again.
  void Stop();

  // The loan of the Hub that serves now (or was opened for a move), null when none does. Owner's thread, like Start and Stop.
  scoped_refptr<HubLoan> Loan() const;

  bool running() const { return host_ != nullptr; }
  int port() const { return host_ ? host_->port() : -1; }
  const std::string& last_error() const { return last_error_; }
  // DesktopHub::Open's answer as JSON text: {"ok":true,"state":"founded","kit":".."} for a new vault (show the Kit, then confirmKit), {"ok":true,"state":"opened",..}.
  const std::string& open_result() const { return open_result_; }
  // Whether the Bonjour advertisement was started (the responder confirms a moment later: bonjour().registered()). A failure to start it is not a failure of the service: the
  // pairing code's ip routes still work.
  bool advertising() const { return bonjour_.running(); }
  // An advertisement the responder refused or never took is asked for again (the network changed, the computer woke, a while went by). Nothing for one that stands.
  void RetryBonjour();
  const SyncBonjour& bonjour() const { return bonjour_; }
  // The routes a pairing code gets by default, as a JSON array.
  std::string Routes() const;

  // One of DesktopHub::Call's actions (status, pairingCode, approve, deny, revoke, command, tree, bonjour, confirmKit, recoveryKit, checkpoint, sync), arguments and answer as
  // JSON text. {"ok":false,"error":"NOT_RUNNING"} when the service is not running. A pairingCode call without "routes" gets this machine's: an ip route for each of lan_hosts
  // (else, when listening on every interface, the machine's own private addresses; else the address it listens on), at most seven or eight of them, on the port the service
  // listens on, and a bonjour route while the responder says the advertisement is registered ({"ok":false,"error":"NO_ROUTE"} when there is none).
  std::string Call(const std::string& action, const std::string& args_json = "{}");

 private:
  struct State;
  class Link;

  bool Fail(const std::string& code);
  bool OpenVault(bool existing_only);
  void LendOpened();
  scoped_refptr<Link> GetLink();
  std::string RoutesJson(int port, const SyncBonjour::Status* bonjour) const;
  // The addresses this Hub listens on, "ipv4:port" (what GET /v2/locate signs, SPEC 10.7): the private addresses of this machine's Wi-Fi and Ethernet ports NOW (LocateHosts, within what the listener
  // is bound to), on the port it listens on. Empty before the listener is up.
  std::vector<std::string> ListeningEndpoints() const;
  std::string CallWithLink(scoped_refptr<Link> link, const std::string& action, const std::string& args_json);
  std::string CallResolved(scoped_refptr<Link> link, const std::string& action, const std::string& args_json);  // posts to the host thread and waits

  SyncHubServiceOptions options_;
  EventSink events_;
  std::unique_ptr<State> state_;
  std::unique_ptr<SyncHttpHost> host_;
  bool offline_ = false;  // opened by OpenForMove
  std::atomic<int> serving_port_{-1};  // the port once the listener is up (read by the host thread for ListeningEndpoints)
  SyncBonjour bonjour_;
  base::Lock link_lock_;
  scoped_refptr<Link> link_ GUARDED_BY(link_lock_);  // what Call needs, while the service runs: the thread's task runner and the core to run on it
  std::string last_error_;
  std::string open_result_;
};

}  // namespace crescent

#endif  // CRESCENT_SYNC_HUB_SERVICE_H_
