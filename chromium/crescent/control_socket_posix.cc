// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_socket.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/posix/eintr_wrapper.h"
#include "base/posix/safe_strerror.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/default_tick_clock.h"
#include "build/build_config.h"

namespace crescent {

namespace {

// Waiting connections the system holds before this process takes them.
constexpr int kBacklog = 16;

// A Unix socket that does not block and that no child process gets.
base::ScopedFD NewSocket() {
#if BUILDFLAG(IS_MAC)
  base::ScopedFD fd(socket(AF_UNIX, SOCK_STREAM, 0));
  // macOS cannot make it so at once: the flag is set by the very next call.
  if (fd.is_valid() && (fcntl(fd.get(), F_SETFD, FD_CLOEXEC) != 0 || !base::SetNonBlocking(fd.get()))) {
    const int error = errno;  // closing may change it, and the caller says why
    fd.reset();
    errno = error;
  }
  return fd;
#else
  return base::ScopedFD(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
#endif
}

// The next connection of `server`, closed in child processes under the same rule. Invalid, with errno, when none could be taken.
base::ScopedFD AcceptFrom(int server) {
#if BUILDFLAG(IS_MAC)
  const int taken = HANDLE_EINTR(accept(server, nullptr, nullptr));
  // The very next call, as for the listener. It does not fail on a descriptor that is open.
  if (taken >= 0) fcntl(taken, F_SETFD, FD_CLOEXEC);
  return base::ScopedFD(taken);
#else
  return base::ScopedFD(HANDLE_EINTR(accept4(server, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK)));
#endif
}

}  // namespace

bool ControlPeerAllowed(uid_t own_user, const net::UnixDomainServerSocket::Credentials& peer) { return peer.user_id == own_user; }

ControlListener::Options::Options() : stops(base::MakeRefCounted<ControlStops>()) {}
ControlListener::Options::Options(const Options&) = default;
ControlListener::Options::~Options() = default;

ControlListener::ControlListener(Options options) : options_(std::move(options)) {}

ControlListener::~ControlListener() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  CloseServer();
  // After the socket is closed. The service removes its files on another sequence, which may have run before this listener bound.
  if (bound_) unlink(options_.socket_path.c_str());
  weak_.InvalidateWeakPtrs();
  connections_.clear();
}

std::string ControlListener::Listen() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return Open();
}

std::string ControlListener::Open() {
  const std::string& path = options_.socket_path;
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  if (path.empty() || path.size() >= sizeof(address.sun_path)) return "no Unix socket can have the path " + path;
  base::span(address.sun_path).copy_prefix_from(base::span(path));
  unlink(path.c_str());  // this process's own name: nothing else listens at it
  base::ScopedFD server = NewSocket();
  if (!server.is_valid()) return "cannot make a socket: " + base::safe_strerror(errno);
  if (bind(server.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
    const int error = errno;  // before building the message, which may change it
    return "cannot listen at " + path + ": " + base::safe_strerror(error);
  }
  bound_ = true;
  // bind() takes the umask off 0777. The folder lets nobody else in, and the tool wants the socket itself closed to others too: before anything can connect.
  if (chmod(path.c_str(), 0600) != 0) return "cannot set the mode of " + path;
  if (listen(server.get(), kBacklog) != 0) {
    const int error = errno;
    return "cannot listen at " + path + ": " + base::safe_strerror(error);
  }
  server_ = std::move(server);
  WatchForConnections();
  return std::string();
}

void ControlListener::CloseServer() {
  reopen_timer_.Stop();
  retry_timer_.Stop();
  accept_watcher_.reset();  // before the descriptor goes
  server_.reset();
}

void ControlListener::WatchForConnections() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!server_.is_valid()) return;
  accept_watcher_ = base::FileDescriptorWatcher::WatchReadable(server_.get(), base::BindRepeating(&ControlListener::Accept, weak_.GetWeakPtr()));
}

// Takes one connection; the watcher calls again while more are waiting.
void ControlListener::Accept() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!server_.is_valid()) return;
  base::ScopedFD fd = AcceptFrom(server_.get());
  if (!fd.is_valid()) {
    const int error = errno;
    if (error == EAGAIN || error == EWOULDBLOCK || error == ECONNABORTED) return;
    LOG(ERROR) << "Crescent control: accepting a connection failed: " << base::safe_strerror(error);
    // Watched again after a while: a failure such as no descriptor left would otherwise come back at once, for ever.
    accept_watcher_.reset();
    retry_timer_.Start(FROM_HERE, base::Seconds(1), this, &ControlListener::WatchForConnections);
    return;
  }
#if BUILDFLAG(IS_MAC)
  // Dropped without a word, and accepting goes on: macOS refuses the option when the other end has already gone, as `crescent instances` does.
  const int on = 1;
  if (!base::SetNonBlocking(fd.get()) || setsockopt(fd.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) != 0) return;
#endif
  // Only the browser's own user. Anyone else's connection closes here, as fd goes, with nothing read from it.
  net::UnixDomainServerSocket::Credentials peer = {};
  if (!net::UnixDomainServerSocket::GetPeerCredentials(fd.get(), &peer) ||
      !ControlPeerAllowed(options_.own_user_for_testing.value_or(geteuid()), peer)) {
    return;
  }
  Sweep();
  // Over eight, the connection is closed at once, as fd goes out of scope.
  if (open_connections() < control::kMaxConnections) {
    connections_.push_back(std::make_unique<ControlConnection>(std::move(fd), options_.token, options_.callbacks, options_.waits, this, options_.stops));
    connections_.back()->Start();
  }
}

size_t ControlListener::open_connections() const {
  return static_cast<size_t>(std::ranges::count_if(connections_, [](const std::unique_ptr<ControlConnection>& connection) { return !connection->closed(); }));
}

void ControlListener::Sweep() {
  std::erase_if(connections_, [](const std::unique_ptr<ControlConnection>& connection) { return connection->closed(); });
}

int64_t ControlListener::NowMs() const {
  const base::TickClock* clock = options_.clock ? options_.clock.get() : base::DefaultTickClock::GetInstance();
  return (clock->NowTicks() - base::TimeTicks()).InMilliseconds();
}

void ControlListener::TokenAccepted(int64_t pid) { throttle_.Right(pid); }

void ControlListener::WrongToken(int64_t pid) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!throttle_.Wrong(pid, NowMs())) return;
  LOG(WARNING) << "Crescent control: " << control::kWrongTokenLimit << " wrong tokens from process " << pid << "; not listening for "
               << control::kWrongTokenClosedMs / 1000 << " seconds";
  CloseServer();
  // A connection that has not said hello could go on guessing.
  for (const std::unique_ptr<ControlConnection>& connection : connections_) {
    if (!connection->said_hello()) connection->Close();
  }
  reopen_timer_.Start(FROM_HERE, base::Milliseconds(control::kWrongTokenClosedMs), this, &ControlListener::CheckLockout);
}

void ControlListener::CheckLockout() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (server_.is_valid()) return;
  const int64_t left = throttle_.ClosedFor(NowMs());
  if (left > 0) {
    reopen_timer_.Start(FROM_HERE, base::Milliseconds(left), this, &ControlListener::CheckLockout);
    return;
  }
  reopen_timer_.Stop();
  const std::string why = Open();
  if (why.empty()) return;
  LOG(ERROR) << "Crescent control: " << why;
  reopen_timer_.Start(FROM_HERE, base::Milliseconds(control::kWrongTokenClosedMs), this, &ControlListener::CheckLockout);
}

void ControlListener::CloseConnections() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A connection that closes is swept from a task of its own, so the list stays as it is here.
  for (const std::unique_ptr<ControlConnection>& connection : connections_) {
    if (connection->stopped()) connection->Close();
  }
}

void ControlListener::CloseThese(const std::vector<std::string>& connections) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  for (const std::unique_ptr<ControlConnection>& connection : connections_) {
    if (connection->said_hello() && std::ranges::find(connections, connection->id()) != connections.end()) connection->Close();
  }
}

void ControlListener::Closed() {
  // The connection is in the middle of its own call: it is taken away from a task of its own.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ControlListener::Sweep, weak_.GetWeakPtr()));
}

}  // namespace crescent
