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
#include <string>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/time/tick_clock.h"
#include "base/timer/timer.h"
#include "crescent/control_connection.h"
#include "native/core/control/server.h"
#include "net/socket/socket_descriptor.h"
#include "net/socket/unix_domain_server_socket_posix.h"

namespace crescent {

// Whether a peer may talk to the browser at all: it is the browser's own user. Another user's connection is closed before a byte of it is read.
bool ControlPeerAllowed(uid_t own_user, const net::UnixDomainServerSocket::Credentials& peer);

// Sets close-on-exec on every open descriptor of this process that is a Unix socket bound to `path`, and says how many there are. Chromium makes the listening
// socket without the flag and keeps the descriptor to itself, so it is found by the name it was bound to.
int CloseOnExecForSocket(const std::string& path);

class ControlListener : public ControlConnection::Owner {
 public:
  struct Options {
    Options();
    Options(const Options&);
    ~Options();
    std::string socket_path;
    std::string token;  // this launch's
    ControlCallbacks callbacks;
    raw_ptr<const base::TickClock> clock = nullptr;  // for the lockout; null uses the system's
  };

  explicit ControlListener(Options options);
  ControlListener(const ControlListener&) = delete;
  ControlListener& operator=(const ControlListener&) = delete;
  ~ControlListener() override;

  // Binds and listens. Empty, else why not.
  std::string Listen();
  // Opens the socket again when the time it was closed for is over. A timer calls it; a test with a clock of its own calls it itself.
  void CheckLockout();

  // For tests.
  bool accepting() const { return server_ != nullptr; }
  size_t open_connections() const;

  // ControlConnection::Owner:
  void TokenAccepted(int64_t pid) override;
  void WrongToken(int64_t pid) override;
  void Closed() override;

 private:
  std::string Open();
  void CloseServer();
  void AcceptNext();
  void Accepted(int result);
  void Sweep();
  int64_t NowMs() const;

  const Options options_;
  control::TokenThrottle throttle_;
  std::unique_ptr<net::UnixDomainServerSocket> server_;
  net::SocketDescriptor accepted_ = net::kInvalidSocket;
  std::vector<std::unique_ptr<ControlConnection>> connections_;
  base::OneShotTimer reopen_timer_;
  base::OneShotTimer retry_timer_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlListener> accept_weak_{this};  // invalidated when the server socket goes
  base::WeakPtrFactory<ControlListener> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_SOCKET_H_
