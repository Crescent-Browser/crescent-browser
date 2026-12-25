// Copyright 2026 Crescent Authors. MIT License.
// The listening socket of the control channel (docs/plans/v0.2/cli-and-agents.md, sections 2.2 and 2.3): a Unix socket that only the person's own user can
// connect to, at most eight connections, and closed for a while after wrong tokens. The rules are native/core/control/server.h. It lives on a thread that can
// watch descriptors (the browser's IO thread), and every method is called there. POSIX only.
#ifndef CRESCENT_CONTROL_SOCKET_H_
#define CRESCENT_CONTROL_SOCKET_H_

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_descriptor_watcher_posix.h"
#include "base/files/scoped_file.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/time/tick_clock.h"
#include "base/timer/timer.h"
#include "crescent/control_connection.h"
#include "native/core/control/server.h"
#include "net/socket/unix_domain_server_socket_posix.h"

namespace crescent {

// Whether a peer may talk to the browser at all: it is the browser's own user. Another user's connection is closed before a byte of it is read.
bool ControlPeerAllowed(uid_t own_user, const net::UnixDomainServerSocket::Credentials& peer);

// The listening socket is made here rather than by net::UnixDomainServerSocket, which keeps its descriptor to itself and leaves it open in child processes.
// No child may hold it: it could answer in the browser's place, and on Linux the tool could not tell (SO_PEERCRED names the process that called listen()). On
// Linux the listener and every connection are close-on-exec from the moment they exist. macOS has no such flag for socket() and accept(), so it is set by the
// very next call.
class ControlListener : public ControlConnection::Owner {
 public:
  struct Options {
    Options();
    Options(const Options&);
    ~Options();
    std::string socket_path;
    std::string token;  // this launch's
    ControlCallbacks callbacks;
    ControlWaits waits;
    raw_ptr<const base::TickClock> clock = nullptr;  // for the lockout; null uses the system's
    std::optional<uid_t> own_user_for_testing;       // who may connect; else this process's own user
    scoped_refptr<ControlStops> stops;               // Stop all's count, the service's own; one of its own for a listener without
  };

  explicit ControlListener(Options options);
  ControlListener(const ControlListener&) = delete;
  ControlListener& operator=(const ControlListener&) = delete;
  // Removes the socket's file when this listener made it: it may have been made after the service removed its files.
  ~ControlListener() override;

  // Binds and listens. Empty, else why not.
  std::string Listen();
  // Opens the socket again when the time it was closed for is over. A timer calls it; a test with a clock of its own calls it itself.
  void CheckLockout();
  // Closes every connection taken before Stop all was last pressed. The socket goes on listening, and one that was waiting to be taken then is taken as new.
  void CloseConnections();
  // Closes the connections with these ids (ControlCall::connection) that are still open.
  void CloseThese(const std::vector<std::string>& connections);

  // For tests.
  bool accepting() const { return server_.is_valid(); }
  size_t open_connections() const;

  // ControlConnection::Owner:
  void TokenAccepted(int64_t pid) override;
  void WrongToken(int64_t pid) override;
  void Closed() override;

 private:
  std::string Open();
  void CloseServer();
  void WatchForConnections();
  void Accept();
  void Sweep();
  int64_t NowMs() const;

  const Options options_;
  control::TokenThrottle throttle_;
  base::ScopedFD server_;
  std::unique_ptr<base::FileDescriptorWatcher::Controller> accept_watcher_;  // of server_
  bool bound_ = false;                                                       // the socket's file is one this listener made
  std::vector<std::unique_ptr<ControlConnection>> connections_;
  base::OneShotTimer reopen_timer_;
  base::OneShotTimer retry_timer_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlListener> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_SOCKET_H_
