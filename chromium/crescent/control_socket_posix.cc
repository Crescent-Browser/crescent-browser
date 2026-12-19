// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_socket.h"

#include <dirent.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/default_tick_clock.h"
#include "build/build_config.h"
#include "net/base/net_errors.h"

namespace crescent {

namespace {

// Waiting connections the system holds before this process takes them.
constexpr int kBacklog = 16;

// Whether `fd` is a Unix socket bound to `path`.
bool IsBoundTo(int fd, const std::string& path) {
  sockaddr_un address{};
  socklen_t length = sizeof(address);
  if (getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) != 0 || address.sun_family != AF_UNIX) return false;
  const std::string_view whole = base::as_string_view(base::span(address.sun_path));
  return whole.substr(0, whole.find('\0')) == path;
}

}  // namespace

bool ControlPeerAllowed(uid_t own_user, const net::UnixDomainServerSocket::Credentials& peer) { return peer.user_id == own_user; }

int CloseOnExecForSocket(const std::string& path) {
  int found = 0;
  DIR* const directory = opendir("/dev/fd");
  if (!directory) return 0;
  while (const dirent* entry = readdir(directory)) {
    const std::string name(entry->d_name);
    int fd = -1;
    if (!base::StringToInt(name, &fd) || fd == dirfd(directory) || !IsBoundTo(fd, path)) continue;
    // A connection that was accepted has its listener's name too; it is marked like the listener and counted.
    if (base::SetCloseOnExec(fd)) ++found;
  }
  closedir(directory);
  return found;
}

ControlListener::Options::Options() = default;
ControlListener::Options::Options(const Options&) = default;
ControlListener::Options::~Options() = default;

ControlListener::ControlListener(Options options) : options_(std::move(options)) {}

ControlListener::~ControlListener() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  CloseServer();
  weak_.InvalidateWeakPtrs();
  connections_.clear();
}

std::string ControlListener::Listen() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return Open();
}

std::string ControlListener::Open() {
  unlink(options_.socket_path.c_str());  // this process's own name: nothing else listens at it
  auto server = std::make_unique<net::UnixDomainServerSocket>(base::BindRepeating(&ControlPeerAllowed, geteuid()), /*use_abstract_namespace=*/false);
  const int result = server->BindAndListen(options_.socket_path, kBacklog);
  if (result != net::OK) return "cannot listen at " + options_.socket_path + ": " + net::ErrorToString(result);
  // bind() takes the umask off 0777. The folder lets nobody else in, and the tool wants the socket itself closed to others too.
  if (chmod(options_.socket_path.c_str(), 0600) != 0) return "cannot set the mode of " + options_.socket_path;
  // No child may hold the listener: it could answer in the browser's place, and the tool goes by who last used the socket.
  if (CloseOnExecForSocket(options_.socket_path) < 1) return "cannot find the listening socket to close it in child processes";
  server_ = std::move(server);
  AcceptNext();
  return std::string();
}

void ControlListener::CloseServer() {
  accept_weak_.InvalidateWeakPtrs();
  reopen_timer_.Stop();
  retry_timer_.Stop();
  server_.reset();  // cancels the accept and closes the descriptor
  if (accepted_ != net::kInvalidSocket) {
    close(accepted_);
    accepted_ = net::kInvalidSocket;
  }
}

void ControlListener::AcceptNext() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!server_) return;
  const int result =
      server_->AcceptSocketDescriptor(&accepted_, base::BindOnce(&ControlListener::Accepted, accept_weak_.GetWeakPtr()));
  if (result != net::ERR_IO_PENDING) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ControlListener::Accepted, accept_weak_.GetWeakPtr(), result));
  }
}

void ControlListener::Accepted(int result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (result != net::OK) {
    LOG(ERROR) << "Crescent control: accepting a connection failed: " << net::ErrorToString(result);
    retry_timer_.Start(FROM_HERE, base::Seconds(1), this, &ControlListener::AcceptNext);
    return;
  }
  base::ScopedFD fd(accepted_);
  accepted_ = net::kInvalidSocket;
  bool usable = fd.is_valid() && base::SetCloseOnExec(fd.get()) && base::SetNonBlocking(fd.get());
#if BUILDFLAG(IS_MAC)
  const int on = 1;
  usable = usable && setsockopt(fd.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) == 0;
#endif
  Sweep();
  // Over eight, the connection is closed at once, as fd goes out of scope.
  if (usable && open_connections() < control::kMaxConnections) {
    connections_.push_back(std::make_unique<ControlConnection>(std::move(fd), options_.token, options_.callbacks, this));
    connections_.back()->Start();
  }
  AcceptNext();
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
  if (server_) return;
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

void ControlListener::Closed() {
  // The connection is in the middle of its own call: it is taken away from a task of its own.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ControlListener::Sweep, weak_.GetWeakPtr()));
}

}  // namespace crescent
