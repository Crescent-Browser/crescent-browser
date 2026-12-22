// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_http_host.h"

#include <stdint.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "net/base/io_buffer.h"
#include "net/base/ip_address.h"
#include "net/base/ip_endpoint.h"
#include "net/base/net_errors.h"
#include "net/http/http_util.h"
#include "net/log/net_log_source.h"
#include "net/socket/stream_socket.h"
#include "net/socket/tcp_server_socket.h"
#include "net/traffic_annotation/network_traffic_annotation.h"

namespace crescent {
namespace {

constexpr size_t kReadChunk = 64 * 1024;
constexpr size_t kMaxTarget = 2048;
constexpr size_t kMaxHeaderLines = 64;
constexpr size_t kMaxContentLengthDigits = 12;
constexpr size_t kOrdinaryBody = 1024 * 1024;
constexpr size_t kMaxDrain = 1024 * 1024;  // bytes a refused client may still send before the connection is closed on it
constexpr base::TimeDelta kDrainTime = base::Seconds(2);

constexpr net::NetworkTrafficAnnotationTag kAnnotation = net::DefineNetworkTrafficAnnotation("crescent_sync_hub_answer", R"(
    semantic {
      sender: "Crescent sync Hub"
      description:
        "The answer to a request from one of the person's own paired devices (a phone) to the Hub that this browser hosts for them on the local network: "
        "end-to-end encrypted sync records, or a pairing step."
      trigger: "A paired device syncs or asks to pair; the person has turned device sync on."
      data: "Encrypted sync records and public keys; no page content in the clear."
      destination: OTHER
      destination_other: "A device the person paired, on the same network"
    }
    policy {
      cookies_allowed: NO
      setting: "Settings > Sync, off until the person turns it on."
      policy_exception_justification: "Not implemented: a local service the person starts."
    })");

const char* Reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 410: return "Gone";
    case 413: return "Content Too Large";
    case 417: return "Expectation Failed";
    case 426: return "Upgrade Required";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    default: return "Status";
  }
}

// A request the host refuses before the handler sees it: the HTTP status and the protocol's error code for the JSON body.
struct Refusal {
  int status = 0;  // 0: accepted
  const char* code = "";
};

bool VisibleAscii(std::string_view text) {
  for (char c : text) {
    if (static_cast<unsigned char>(c) < 0x21 || static_cast<unsigned char>(c) > 0x7e) {
      return false;
    }
  }
  return true;
}

// The header value may hold horizontal tabs and printable bytes, never a control character.
bool CleanValue(std::string_view text) {
  for (char c : text) {
    const unsigned char u = static_cast<unsigned char>(c);
    if ((u < 0x20 && u != '\t') || u == 0x7f) {
      return false;
    }
  }
  return true;
}

// Splits `head` (the request line and the header lines, without the blank line) and fills the request. Strict on purpose: bare CR or LF, folded or repeated
// headers, a second Content-Length, chunked bodies and Expect are refused, because every one of them is a way for two parsers to read one request two ways.
Refusal ParseHead(std::string_view head, sync::HttpRequest* request, uint64_t* content_length) {
  const Refusal bad{400, "BAD_REQUEST"};
  std::vector<std::string_view> lines;
  size_t start = 0;
  for (;;) {
    const size_t end = head.find("\r\n", start);
    const std::string_view line = head.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    if (line.find_first_of("\r\n") != std::string_view::npos) {
      return bad;
    }
    lines.push_back(line);
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 2;
  }
  if (lines.size() > kMaxHeaderLines + 1) {
    return {431, "BAD_REQUEST"};
  }

  // METHOD SP target SP HTTP/1.x
  const std::string_view first = lines[0];
  const size_t one = first.find(' ');
  const size_t two = one == std::string_view::npos ? one : first.find(' ', one + 1);
  if (two == std::string_view::npos) {
    return bad;
  }
  const std::string_view method = first.substr(0, one);
  const std::string_view target = first.substr(one + 1, two - one - 1);
  const std::string_view version = first.substr(two + 1);
  if (method.empty() || method.size() > 16 || target.empty() || target.size() > kMaxTarget || target[0] != '/' || !VisibleAscii(target) ||
      (version != "HTTP/1.1" && version != "HTTP/1.0")) {
    return bad;
  }
  for (char c : method) {
    if (c < 'A' || c > 'Z') {
      return bad;
    }
  }
  request->method = std::string(method);
  request->target = std::string(target);

  std::optional<uint64_t> length;
  for (size_t i = 1; i < lines.size(); ++i) {
    const std::string_view line = lines[i];
    const size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0) {
      return bad;  // also a folded line (it starts with a space) or a line without a name
    }
    const std::string_view name = line.substr(0, colon);
    if (!net::HttpUtil::IsToken(name)) {
      return bad;
    }
    const std::string_view value = base::TrimWhitespaceASCII(line.substr(colon + 1), base::TRIM_ALL);
    if (!CleanValue(value)) {
      return bad;
    }
    const std::string lower = base::ToLowerASCII(name);
    if (!request->headers.emplace(lower, std::string(value)).second) {
      return bad;  // a repeated header: which one counts is for the parser to guess
    }
    if (lower == "transfer-encoding") {
      return {501, "BAD_REQUEST"};
    }
    if (lower == "expect") {
      return {417, "BAD_REQUEST"};
    }
    if (lower == "content-length") {
      uint64_t parsed = 0;
      if (value.empty() || value.size() > kMaxContentLengthDigits || value.find_first_not_of("0123456789") != std::string_view::npos ||
          !base::StringToUint64(value, &parsed)) {
        return bad;
      }
      length = parsed;
    }
  }
  *content_length = length.value_or(0);
  return {};
}

bool HeaderNameOrValueIsSafe(const std::string& text) {
  return text.find_first_of("\r\n") == std::string::npos;
}

}  // namespace

class SyncHttpHost::Impl {
 public:
  Impl(const Handler& handler, const BodyLimit& body_limit, const SyncHttpLimits& limits)
      : handler_(handler), body_limit_(body_limit), limits_(limits) {}
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;
  ~Impl();

  // On the host thread. Returns the bound port, or -1.
  int Listen(const std::string& address, int port) {
    net::IPAddress ip;
    if (!ip.AssignFromIPLiteral(address) || !ip.IsIPv4() || port < 0 || port > 65535) {
      return -1;
    }
    auto listener = std::make_unique<net::TCPServerSocket>(nullptr, net::NetLogSource());
    net::IPEndPoint local;
    if (listener->Listen(net::IPEndPoint(ip, static_cast<uint16_t>(port)), /*backlog=*/16, /*ipv6_only=*/std::nullopt) != net::OK ||
        listener->GetLocalAddress(&local) != net::OK) {
      return -1;
    }
    listener_ = std::move(listener);
    AcceptLoop();
    return local.port();
  }

 private:
  class Connection;

  // One connection per turn: a request is handled in the turn it is accepted in, and a loop that kept accepting while clients kept arriving would starve every
  // other task (the timers, the deletion of finished connections, so the cap could fill with connections that are over).
  void AcceptLoop() {
    const int rv = listener_->Accept(&accepted_, base::BindOnce(&Impl::OnAccept, base::Unretained(this)), &peer_);
    if (rv != net::ERR_IO_PENDING) {
      OnAccept(rv);
    }
  }

  void OnAccept(int rv) {
    if (Accepted(rv)) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Impl::AcceptLoop, weak_factory_.GetWeakPtr()));
    }
  }

  // False: stop accepting (the listener failed). Defined after Connection.
  bool Accepted(int rv);

  // A connection that is done asks to be deleted after its own callback has returned. Defined after Connection.
  void Retire(Connection* connection);
  void Erase(Connection* connection) { connections_.erase(connection); }

  const base::raw_ref<const Handler> handler_;
  const base::raw_ref<const BodyLimit> body_limit_;
  const base::raw_ref<const SyncHttpLimits> limits_;
  std::unique_ptr<net::TCPServerSocket> listener_;
  std::unique_ptr<net::StreamSocket> accepted_;
  net::IPEndPoint peer_;  // of the connection accepted_ holds
  std::map<Connection*, std::unique_ptr<Connection>> connections_;
  int large_bodies_ = 0;
  base::WeakPtrFactory<Impl> weak_factory_{this};
};

class SyncHttpHost::Impl::Connection {
 public:
  // `peer` is the address the connection came from, as text: the handler is told, to budget the anonymous routes (sync/locate_budget.h).
  Connection(Impl* host, std::unique_ptr<net::StreamSocket> socket, std::string peer)
      : host_(host), socket_(std::move(socket)), read_buffer_(base::MakeRefCounted<net::IOBufferWithSize>(kReadChunk)), peer_(std::move(peer)) {}
  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;
  ~Connection() = default;

  void Start() {
    deadline_.Start(FROM_HERE, host_->limits_->header_timeout, base::BindOnce(&Connection::OnDeadline, base::Unretained(this)));
    ReadMore();
  }

 private:
  enum class Phase { kHead, kBody, kHeld, kWriting, kDraining, kDone };

  void ReadMore() {
    for (;;) {
      const int rv = socket_->Read(read_buffer_.get(), kReadChunk, base::BindOnce(&Connection::OnRead, weak_factory_.GetWeakPtr()));
      if (rv == net::ERR_IO_PENDING) {
        read_pending_ = true;
        return;
      }
      if (!Consume(rv)) {
        return;
      }
    }
  }

  void OnRead(int rv) {
    read_pending_ = false;
    if (Consume(rv)) {
      ReadMore();
    }
  }

  // True: keep reading.
  bool Consume(int rv) {
    if (rv <= 0) {  // the peer closed or the read failed: nobody is left to answer
      Finish();
      return false;
    }
    if (phase_ == Phase::kDraining) {
      drained_ += static_cast<size_t>(rv);
      if (drained_ > kMaxDrain) {
        Finish();
        return false;
      }
      return true;
    }
    if (phase_ != Phase::kHead && phase_ != Phase::kBody) {
      return false;  // already answering (a read that was pending when the deadline struck): nothing more is read
    }
    input_.append(read_buffer_->data(), static_cast<size_t>(rv));
    return Advance();
  }

  // True: keep reading.
  bool Advance() {
    if (phase_ == Phase::kHead) {
      const size_t end = input_.find("\r\n\r\n");
      if (end == std::string::npos) {
        if (input_.size() > host_->limits_->max_header_bytes) {
          Refuse(431, "BAD_REQUEST");
          return false;
        }
        return true;
      }
      if (end + 4 > host_->limits_->max_header_bytes) {
        Refuse(431, "BAD_REQUEST");
        return false;
      }
      const Refusal refusal = ParseHead(std::string_view(input_).substr(0, end), &request_, &body_length_);
      if (refusal.status) {
        Refuse(refusal.status, refusal.code);
        return false;
      }
      const size_t limit = host_->body_limit_.get()(request_.method, request_.target);
      if (body_length_ > limit) {
        Refuse(413, "TOO_LARGE");  // before a byte of the body is read
        return false;
      }
      if (body_length_ > kOrdinaryBody) {
        // Who is asking is not known until the body is in (the signature covers it), so the memory a stranger can make the host hold is bounded here: a few
        // large bodies at a time, each buffered only as it arrives.
        if (host_->large_bodies_ >= host_->limits_->max_large_bodies) {
          Refuse(503, "BUSY");
          return false;
        }
        ++host_->large_bodies_;
        holds_large_slot_ = true;
      }
      input_.erase(0, end + 4);
      phase_ = Phase::kBody;
      deadline_.Start(FROM_HERE, host_->limits_->body_timeout + base::Seconds(static_cast<int64_t>(body_length_ / std::max<size_t>(host_->limits_->min_body_rate, 1))),
                      base::BindOnce(&Connection::OnDeadline, base::Unretained(this)));
    }
    if (phase_ == Phase::kBody) {
      if (input_.size() < body_length_) {
        return true;
      }
      request_.body = input_.substr(0, static_cast<size_t>(body_length_));
      input_.clear();
      input_.shrink_to_fit();
      deadline_.Stop();
      Dispatch();
      return false;
    }
    return false;
  }

  void Dispatch() {
    request_.peer = peer_;
    sync::HttpResponse response = host_->handler_.get()(request_, false);
    if (response.wait_ms > 0) {
      hold_until_ = base::TimeTicks::Now() + base::Milliseconds(response.wait_ms);
      phase_ = Phase::kHeld;
      poll_.Start(FROM_HERE, host_->limits_->poll_interval, base::BindRepeating(&Connection::Poll, base::Unretained(this)));
      return;
    }
    Respond(std::move(response), /*read_to_the_end=*/true);
  }

  void Poll() {
    if (!socket_->IsConnected()) {  // the peer gave up while its request was held
      Finish();
      return;
    }
    sync::HttpResponse again = host_->handler_.get()(request_, true);
    if (again.wait_ms > 0 && base::TimeTicks::Now() < hold_until_) {
      return;
    }
    again.wait_ms = 0;  // answered, or out of time: what it has is the answer
    poll_.Stop();
    Respond(std::move(again), /*read_to_the_end=*/true);
  }

  // The host refuses a request it could not or would not read to its end: the answer is written, then the client is let to finish sending for a moment
  // (closing a socket with unread input resets the connection, and the reset can take the answer with it).
  void Refuse(int status, const char* code) {
    sync::HttpResponse response;
    response.status = status;
    response.headers["Content-Type"] = "application/json";
    response.body = std::string("{\"ok\":false,\"error\":\"") + code + "\"}";
    Respond(std::move(response), /*read_to_the_end=*/false);
  }

  void Respond(sync::HttpResponse response, bool read_to_the_end) {
    deadline_.Stop();
    poll_.Stop();
    phase_ = Phase::kWriting;
    drain_after_write_ = !read_to_the_end;
    const int status = response.status >= 100 && response.status <= 599 ? response.status : 500;
    std::string out = "HTTP/1.1 " + base::NumberToString(status) + " " + Reason(status) + "\r\nContent-Length: " +
                      base::NumberToString(response.body.size()) + "\r\nConnection: close\r\n";
    for (const auto& header : response.headers) {
      const std::string name = base::ToLowerASCII(header.first);
      if (name == "content-length" || name == "connection" || name == "transfer-encoding" || !HeaderNameOrValueIsSafe(header.first) ||
          !HeaderNameOrValueIsSafe(header.second)) {
        continue;  // the host decides framing; a header that could split the answer is dropped
      }
      out += header.first + ": " + header.second + "\r\n";
    }
    out += "\r\n";
    out += response.body;
    const size_t size = out.size();
    write_buffer_ = base::MakeRefCounted<net::DrainableIOBuffer>(base::MakeRefCounted<net::StringIOBuffer>(std::move(out)), size);
    deadline_.Start(FROM_HERE, host_->limits_->write_timeout, base::BindOnce(&Connection::OnDeadline, base::Unretained(this)));
    WriteMore();
  }

  void WriteMore() {
    for (;;) {
      if (write_buffer_->BytesRemaining() == 0) {
        AfterWrite();
        return;
      }
      const int rv = socket_->Write(write_buffer_.get(), write_buffer_->BytesRemaining(),
                                    base::BindOnce(&Connection::OnWrite, weak_factory_.GetWeakPtr()), kAnnotation);
      if (rv == net::ERR_IO_PENDING) {
        return;
      }
      if (rv <= 0) {
        Finish();
        return;
      }
      write_buffer_->DidConsume(rv);
    }
  }

  void OnWrite(int rv) {
    if (rv <= 0) {
      Finish();
      return;
    }
    write_buffer_->DidConsume(rv);
    WriteMore();
  }

  void AfterWrite() {
    if (!drain_after_write_ || read_pending_) {  // a read still pending (the deadline struck) cannot be joined by a second one
      Finish();
      return;
    }
    phase_ = Phase::kDraining;
    deadline_.Start(FROM_HERE, kDrainTime, base::BindOnce(&Connection::OnDeadline, base::Unretained(this)));
    ReadMore();
  }

  void OnDeadline() {
    if (phase_ == Phase::kHead || phase_ == Phase::kBody) {
      Refuse(408, "TIMEOUT");
      return;
    }
    Finish();  // a peer that does not take its answer, or a drain that ran out of time
  }

  void Finish() {
    if (phase_ == Phase::kDone) {
      return;
    }
    phase_ = Phase::kDone;
    if (holds_large_slot_) {
      holds_large_slot_ = false;
      --host_->large_bodies_;
    }
    deadline_.Stop();
    poll_.Stop();
    socket_->Disconnect();
    host_->Retire(this);
  }

  const raw_ptr<Impl> host_;
  std::unique_ptr<net::StreamSocket> socket_;
  scoped_refptr<net::IOBufferWithSize> read_buffer_;
  scoped_refptr<net::DrainableIOBuffer> write_buffer_;
  Phase phase_ = Phase::kHead;
  std::string input_;
  sync::HttpRequest request_;
  const std::string peer_;
  uint64_t body_length_ = 0;
  size_t drained_ = 0;
  bool drain_after_write_ = false;
  bool read_pending_ = false;
  bool holds_large_slot_ = false;
  base::TimeTicks hold_until_;
  base::OneShotTimer deadline_;
  base::RepeatingTimer poll_;
  base::WeakPtrFactory<Connection> weak_factory_{this};
};

SyncHttpHost::Impl::~Impl() = default;

void SyncHttpHost::Impl::Retire(Connection* connection) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Impl::Erase, weak_factory_.GetWeakPtr(), connection));
}

bool SyncHttpHost::Impl::Accepted(int rv) {
  if (rv != net::OK) {
    LOG(ERROR) << "sync hub: accept failed: " << net::ErrorToString(rv);
    return false;
  }
  std::unique_ptr<net::StreamSocket> socket = std::move(accepted_);
  if (limits_->peer_filter && !limits_->peer_filter(peer_.address())) {
    return true;  // not a network the person's devices are on: closed as it goes out of scope
  }
  if (static_cast<int>(connections_.size()) >= limits_->max_connections) {
    return true;  // too many: the socket is closed as it goes out of scope
  }
  auto connection = std::make_unique<Connection>(this, std::move(socket), peer_.address().ToString());
  Connection* raw = connection.get();
  connections_.emplace(raw, std::move(connection));
  raw->Start();
  return true;
}

SyncHttpHost::SyncHttpHost(Handler handler, BodyLimit body_limit, SyncHttpLimits limits)
    : handler_(std::move(handler)), body_limit_(std::move(body_limit)), limits_(limits) {}

SyncHttpHost::~SyncHttpHost() {
  Stop();
}

int SyncHttpHost::Start(const std::string& address, int port) {
  if (thread_) {
    return -1;  // already running
  }
  thread_ = std::make_unique<base::Thread>("CrescentSyncHub");
  if (!thread_->StartWithOptions(base::Thread::Options(base::MessagePumpType::IO, 0))) {
    thread_.reset();
    return -1;
  }
  impl_ = std::make_unique<Impl>(handler_, body_limit_, limits_);
  base::WaitableEvent bound;
  int result = -1;
  thread_->task_runner()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](Impl* impl, std::string address, int port, int* result, base::WaitableEvent* bound) {
                       *result = impl->Listen(address, port);
                       bound->Signal();
                     },
                     impl_.get(), address, port, &result, &bound));
  bound.Wait();
  if (result < 0) {
    Stop();
    return -1;
  }
  port_ = result;
  return port_;
}

void SyncHttpHost::Stop() {
  if (!thread_) {
    return;
  }
  // The connections, their sockets and timers belong to the host thread: they are deleted there, then the thread is joined.
  thread_->task_runner()->PostTask(FROM_HERE, base::BindOnce([](std::unique_ptr<Impl>) {}, std::move(impl_)));
  thread_->Stop();
  thread_.reset();
  port_ = -1;
}

scoped_refptr<base::SingleThreadTaskRunner> SyncHttpHost::task_runner() const {
  return thread_ ? thread_->task_runner() : nullptr;
}

}  // namespace crescent
