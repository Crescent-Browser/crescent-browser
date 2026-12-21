// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_connection.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <string_view>
#include <utility>

#include "base/base64url.h"
#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/posix/eintr_wrapper.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "native/core/control/grants.h"
#include "native/core/control/run_dir.h"

#if BUILDFLAG(IS_MAC)
#include <dlfcn.h>
#include <libproc.h>
#include <sys/proc_info.h>
#endif

namespace crescent {

namespace {

// How much is read at once.
constexpr size_t kChunk = size_t{64} << 10;

// 16 random bytes, so that no connection's id can be guessed.
std::string NewConnectionId() {
  std::string id;
  base::Base64UrlEncode(base::RandBytesAsVector(16), base::Base64UrlEncodePolicy::OMIT_PADDING, &id);
  return id;
}

// The program of a process, for the script log; empty when the system will not say.
std::string ProgramOf(int64_t pid) {
  if (pid <= 0) return std::string();
#if BUILDFLAG(IS_MAC)
  std::array<char, PROC_PIDPATHINFO_MAXSIZE> path{};
  const int length = proc_pidpath(static_cast<int>(pid), path.data(), static_cast<uint32_t>(path.size()));
  return length > 0 ? std::string(base::as_string_view(base::span(path).first(static_cast<size_t>(length)))) : std::string();
#else
  base::FilePath target;
  const base::FilePath link = base::FilePath("/proc").Append(base::NumberToString(pid)).Append("exe");
  return base::ReadSymbolicLink(link, &target) ? target.value() : std::string();
#endif
}

// The app or program that started a caller. `program` is the whole path of its file, as the system knows it, since any program can be given another's name.
// With no file (another user's process, or one whose file was deleted) it is the name alone, marked as that (control::StarterByName).
struct Starter {
  std::string program;
  int64_t pid = 0;
};

#if BUILDFLAG(IS_MAC)
// The app macOS holds responsible for `pid`, which is what a permission dialog of the system names: a terminal or an editor, rather than the shell or the
// tool in between. Else its parent.
int64_t StarterPid(int64_t pid) {
  using Responsible = pid_t (*)(pid_t);
  // Not in any header: looked up, so that a macOS without it gives the parent.
  static const auto responsible = reinterpret_cast<Responsible>(dlsym(RTLD_DEFAULT, "responsibility_get_pid_responsible_for_pid"));
  if (responsible) {
    const pid_t app = responsible(static_cast<pid_t>(pid));
    if (app > 1 && app != static_cast<pid_t>(pid)) return app;
  }
  struct proc_bsdinfo info = {};
  if (proc_pidinfo(static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != static_cast<int>(sizeof(info))) return 0;
  return info.pbi_ppid;
}

std::string ProgramOrNameOf(int64_t pid) {
  std::string program = ProgramOf(pid);
  if (!program.empty()) return program;
  std::array<char, 2 * MAXCOMLEN + 1> name{};
  const int length = proc_name(static_cast<int>(pid), name.data(), static_cast<uint32_t>(name.size()));
  return length > 0 ? control::StarterByName(base::as_string_view(base::span(name).first(static_cast<size_t>(length)))) : std::string();
}

Starter StarterOf(int64_t pid) {
  Starter starter;
  if (pid <= 0) return starter;
  const int64_t from = StarterPid(pid);
  if (from <= 0) return starter;
  starter.pid = from;
  starter.program = ProgramOrNameOf(from);
  return starter;
}
#else
// Read with the system's own calls: this runs on the listener's thread, where //base refuses to block, and /proc does not.
std::string ReadProc(int64_t pid, const char* file) {
  const std::string path = "/proc/" + base::NumberToString(pid) + "/" + file;
  const base::ScopedFD fd(HANDLE_EINTR(open(path.c_str(), O_RDONLY | O_CLOEXEC)));
  if (!fd.is_valid()) return std::string();
  std::array<char, 1024> bytes{};
  const ssize_t length = HANDLE_EINTR(read(fd.get(), bytes.data(), bytes.size()));
  return length > 0 ? std::string(base::as_string_view(base::span(bytes).first(static_cast<size_t>(length)))) : std::string();
}

// The parent process: what /proc/<pid>/exe names, else its `comm`.
Starter StarterOf(int64_t pid) {
  Starter starter;
  if (pid <= 0) return starter;
  const std::optional<int64_t> parent = control::ParentInProcessStat(ReadProc(pid, "stat"));
  if (!parent || *parent <= 0) return starter;
  starter.pid = *parent;
  starter.program = ProgramOf(*parent);
  if (starter.program.empty()) {
    std::string name = ReadProc(*parent, "comm");
    if (name.ends_with('\n')) name.pop_back();
    starter.program = control::StarterByName(name);
  }
  return starter;
}
#endif

}  // namespace

ControlStops::ControlStops() = default;
ControlStops::~ControlStops() = default;

void ControlStops::Stop() {
  const base::AutoLock no_send_under_way(lock_);
  count_.fetch_add(1);
}

std::optional<ControlStops::Sent> ControlStops::Send(uint64_t taken, int fd, std::string_view bytes, int flags) {
  const base::AutoLock no_stop_until_sent(lock_);
  if (count_.load() != taken) return std::nullopt;
  if (before_send_) before_send_.Run();
  Sent sent;
  sent.length = HANDLE_EINTR(send(fd, bytes.data(), bytes.size(), flags));
  if (sent.length < 0) sent.error = errno;
  return sent;
}

void ControlStops::set_before_send_for_testing(base::RepeatingClosure hook) {
  const base::AutoLock no_send_under_way(lock_);
  before_send_ = std::move(hook);
}

ControlCall::ControlCall() = default;
ControlCall::ControlCall(const ControlCall&) = default;
ControlCall::ControlCall(ControlCall&&) = default;
ControlCall& ControlCall::operator=(ControlCall&&) = default;
ControlCall::~ControlCall() = default;

ControlCallbacks::ControlCallbacks() = default;
ControlCallbacks::ControlCallbacks(const ControlCallbacks&) = default;
ControlCallbacks::~ControlCallbacks() = default;

ControlConnection::ControlConnection(base::ScopedFD fd,
                                     std::string token,
                                     ControlCallbacks callbacks,
                                     ControlWaits waits,
                                     Owner* owner,
                                     scoped_refptr<ControlStops> stops)
    : fd_(std::move(fd)), token_(std::move(token)), callbacks_(std::move(callbacks)), waits_(waits), owner_(owner), stops_(std::move(stops)), chunk_(kChunk) {
  about_.stops = stops_->count();
  if (const std::optional<control::Peer> peer = control::PeerOf(fd_.get())) about_.pid = peer->pid;
  about_.exe = ProgramOf(about_.pid);
  // Now, while the caller is still there to have a parent.
  Starter starter = StarterOf(about_.pid);
  about_.starter = std::move(starter.program);
  about_.starter_pid = starter.pid;
}

ControlConnection::~ControlConnection() = default;

void ControlConnection::Start() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  hello_timer_.Start(FROM_HERE, waits_.hello, this, &ControlConnection::Close);
  Watch();
}

void ControlConnection::Close() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (closed()) return;
  hello_timer_.Stop();
  stall_timer_.Stop();
  read_watcher_.reset();  // before the descriptor goes
  write_watcher_.reset();
  fd_.reset();
  if (said_hello_ && callbacks_.closed) callbacks_.closed.Run(about_.connection);
  owner_->Closed();
}

void ControlConnection::Watch() {
  if (read_watcher_) return;
  read_watcher_ = base::FileDescriptorWatcher::WatchReadable(fd_.get(), base::BindRepeating(&ControlConnection::Readable, weak_.GetWeakPtr()));
}

void ControlConnection::Readable() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (closed()) return;
  const ssize_t length = HANDLE_EINTR(read(fd_.get(), chunk_.data(), chunk_.size()));
  if (length < 0) {
    if (errno != EAGAIN && errno != EWOULDBLOCK) Close();
    return;
  }
  if (length == 0) {
    end_of_input_ = true;
    read_watcher_.reset();
    // A client that leaves while the person is asked has given up: nothing is done for it.
    if (held_) return Close();
  } else {
    // Lines sent ahead of the reply wait their turn. Far more than a request is a client that does not keep the protocol.
    if (held_ && (read_while_held_ += static_cast<size_t>(length)) > control::kMaxRequestLine) return Close();
    in_.Append(base::as_string_view(base::span(chunk_).first(static_cast<size_t>(length))));
  }
  Next();
}

void ControlConnection::Next() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (closed() || busy_) return;
  std::string line;
  const control::LineBuffer::Take take = in_.Next(&line);
  if (take == control::LineBuffer::Take::kNone) {
    if (end_of_input_) Close();  // what came without its newline is never acted on
    return;
  }
  busy_ = true;
  read_watcher_.reset();  // one request at a time
  const bool too_long = take == control::LineBuffer::Take::kTooLong;
  control::RequestLine request;
  if (too_long) {
    request.error = control::MakeError(control::ErrorCode::kTooLarge, "The request is over 1 MiB.");
    close_after_reply_ = true;  // where the next line starts is not known
  }
  if (!said_hello_) {
    if (!too_long) return Hello(line);
    control::Reply reply;
    reply.error = std::move(request.error);
    std::string code;
    return Send(control::ReplyLine(reply, &code), /*then_close=*/true);
  }
  if (!too_long) request = control::ReadRequest(line);
  ControlCall call(about_);
  call.line = std::move(request);
  call.hold = base::BindPostTaskToCurrentDefault(base::BindRepeating(&ControlConnection::Held, weak_.GetWeakPtr()));
  callbacks_.request.Run(std::move(call), base::BindPostTaskToCurrentDefault(base::BindOnce(&ControlConnection::Answered, weak_.GetWeakPtr())));
}

void ControlConnection::Hello(const std::string& line) {
  hello_timer_.Stop();
  control::HelloVerdict verdict = control::ReadHello(line, token_);
  if (verdict.kind == control::HelloVerdict::Kind::kWrongToken) {
    // Closed without a word. The owner may close others, so this one closes first.
    const int64_t pid = about_.pid;
    Owner* const owner = owner_;
    Close();
    owner->WrongToken(pid);
    return;
  }
  if (verdict.kind == control::HelloVerdict::Kind::kRefuse) {
    control::Reply reply;
    reply.error = std::move(verdict.error);
    std::string code;
    return Send(control::ReplyLine(reply, &code), /*then_close=*/true);
  }
  owner_->TokenAccepted(about_.pid);
  said_hello_ = true;
  about_.client = verdict.hello.client_name;
  if (!verdict.hello.client_version.empty()) about_.client += " " + verdict.hello.client_version;
  about_.chat = std::move(verdict.hello.chat);
  about_.connection = NewConnectionId();
  callbacks_.hello.Run(base::BindPostTaskToCurrentDefault(base::BindOnce(&ControlConnection::HelloAnswered, weak_.GetWeakPtr())));
}

void ControlConnection::HelloAnswered(control::HelloData data) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  data.connection = about_.connection;
  control::Reply reply;
  reply.ok = true;
  reply.data = control::HelloDataJson(data);
  std::string code;
  Send(control::ReplyLine(reply, &code), /*then_close=*/false);
}

void ControlConnection::Answered(std::string line) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  held_ = false;
  read_while_held_ = 0;
  Send(std::move(line), close_after_reply_);
}

void ControlConnection::Held(std::string event) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (closed() || !busy_ || replying_) return;
  if (end_of_input_) return Close();
  held_ = true;
  Watch();
  // No line: the request is only to be watched (a read of a page that may take a while).
  if (event.empty()) return;
  out_ += event;
  out_.push_back('\n');
  Flush();
}

void ControlConnection::Send(std::string line, bool then_close) {
  if (closed()) return;
  // After what is left of a progress line, when the other end has not taken it all.
  out_ += line;
  out_.push_back('\n');
  replying_ = true;
  close_after_reply_ = then_close;
  Flush();
}

void ControlConnection::Flush() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (closed()) return;
  while (written_ < out_.size()) {
    const std::string_view rest = std::string_view(out_).substr(written_);
#if BUILDFLAG(IS_MAC)
    constexpr int kSendFlags = 0;  // SO_NOSIGPIPE is set on the socket
#else
    constexpr int kSendFlags = MSG_NOSIGNAL;
#endif
    const std::optional<ControlStops::Sent> sent = stops_->Send(about_.stops, fd_.get(), rest, kSendFlags);
    // Pressed Stop all: a reply that was on its way is not sent, though the call to close has not arrived.
    if (!sent) return Close();
    const ssize_t length = sent->length;
    if (length < 0 && (sent->error == EAGAIN || sent->error == EWOULDBLOCK)) {
      if (!write_watcher_) {
        write_watcher_ = base::FileDescriptorWatcher::WatchWritable(fd_.get(), base::BindRepeating(&ControlConnection::Flush, weak_.GetWeakPtr()));
      }
      stall_timer_.Start(FROM_HERE, waits_.reply_stall, this, &ControlConnection::Close);
      return;
    }
    if (length <= 0) {
      Close();
      return;
    }
    written_ += static_cast<size_t>(length);
  }
  write_watcher_.reset();
  stall_timer_.Stop();
  std::string().swap(out_);
  written_ = 0;
  if (!replying_) return;  // a progress line: the reply is still to come
  replying_ = false;
  if (close_after_reply_) {
    Close();
    return;
  }
  busy_ = false;
  if (!end_of_input_) Watch();
  // A line that is already here is taken from a task of its own, so that many lines are not one deep stack.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ControlConnection::Next, weak_.GetWeakPtr()));
}

}  // namespace crescent
