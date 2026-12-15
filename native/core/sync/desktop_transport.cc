// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/desktop_transport.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <string_view>

namespace crescent::sync {
namespace {

using Clock = std::chrono::steady_clock;
constexpr size_t kHeaderLimit = 16 * 1024;
constexpr auto kRequestTimeout = std::chrono::seconds(4);
constexpr auto kCancelInterval = std::chrono::milliseconds(40);

class Socket {
 public:
  Socket() : fd(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) {}
  ~Socket() { if (fd >= 0) close(fd); }
  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;

  const int fd;
};

class Deadline {
 public:
  Deadline(Clock::time_point pass_deadline, const std::atomic<bool>& cancelled)
      : time_(std::min(pass_deadline, Clock::now() + kRequestTimeout)),
        cancelled_(cancelled) {}

  bool expired() const { return cancelled_ || Clock::now() >= time_; }
  bool Wait(int fd, short events) const {
    while (!expired()) {
      const auto delay = std::clamp(
          std::chrono::ceil<std::chrono::milliseconds>(time_ - Clock::now()),
          std::chrono::milliseconds(0), kCancelInterval);
      pollfd descriptor{fd, events, 0};
      const int ready = poll(&descriptor, 1, static_cast<int>(delay.count()));
      if (ready > 0) return !expired() && (descriptor.revents & events);
      if (ready < 0 && errno != EINTR) return false;
    }
    return false;
  }

 private:
  const Clock::time_point time_;
  const std::atomic<bool>& cancelled_;
};

HttpResponse NoAnswer() { return {.status = 0, .headers = {}, .body = {}}; }

bool RetryIO() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }

// Sends everything this socket does out of one interface. macOS: IP_BOUND_IF, which holds whatever the routing table says (an address that two networks share goes where it was found, not where a VPN's
// route would take it). False when the system refuses (no such interface: it went away since). Other systems have no Bonjour look that would name an interface (the joined-Mac search is macOS only), so
// there it does nothing and says it is fine.
bool BindToInterface(int fd, uint32_t index) {
#if defined(IP_BOUND_IF)
  const unsigned int value = index;
  return setsockopt(fd, IPPROTO_IP, IP_BOUND_IF, &value, sizeof(value)) == 0;
#else
  (void)fd;
  (void)index;
  return true;
#endif
}

bool Connect(int fd, const DesktopHubRoute& route, const Deadline& deadline) {
  if (fd < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) != 0 ||
      fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) return false;
  // A route found on one interface goes out of that one (before the connection, so that not even the first packet takes another way). Refused: no connection.
  if (route.interface_index != 0 && !BindToInterface(fd, route.interface_index)) return false;
#if defined(SO_NOSIGPIPE)
  const int enabled = 1;
  if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0) return false;
#endif
  sockaddr_in destination{};
  destination.sin_family = AF_INET;
  destination.sin_port = htons(route.port);
  if (inet_pton(AF_INET, route.Host().c_str(), &destination.sin_addr) != 1) return false;
  if (connect(fd, reinterpret_cast<const sockaddr*>(&destination), sizeof(destination)) != 0) {
    if (errno != EINPROGRESS || !deadline.Wait(fd, POLLOUT)) return false;
    int result = 0;
    socklen_t length = sizeof(result);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &result, &length) != 0 || result != 0) return false;
  }
  sockaddr_in peer{};
  socklen_t length = sizeof(peer);
  return !deadline.expired() &&
         getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &length) == 0 &&
         peer.sin_family == AF_INET && peer.sin_port == destination.sin_port &&
         peer.sin_addr.s_addr == destination.sin_addr.s_addr;
}

bool HeaderName(std::string_view text) {
  return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-';
  });
}

bool HeaderValue(std::string_view text) {
  return std::all_of(text.begin(), text.end(), [](unsigned char c) {
    return c >= 0x20 && c <= 0x7e;
  });
}

std::string Lower(std::string_view name) {
  std::string result(name);
  for (char& c : result) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return result;
}

bool Write(int fd, const DesktopHubRoute& route, const HttpRequest& request,
           const Deadline& deadline) {
  if ((request.method != "GET" && request.method != "POST") ||
      !request.target.starts_with("/v2/") ||
      request.target.find_first_of(" \\#") != std::string::npos ||
      !HeaderValue(request.target) || request.body.size() > RequestBodyLimit(request.target)) return false;
  std::string header = request.method + " " + request.target + " HTTP/1.1\r\nHost: " +
      route.Host() + ":" + std::to_string(route.port) + "\r\nContent-Length: " +
      std::to_string(request.body.size()) + "\r\nConnection: close\r\n";
  for (const auto& [name, value] : request.headers) {
    if (!HeaderName(name) || !HeaderValue(value)) return false;
    const std::string normalized = Lower(name);
    if (!normalized.starts_with("crescent-")) return false;
    header += name + ": " + value + "\r\n";
  }
  header += "\r\n";
  if (header.size() > kHeaderLimit) return false;
  constexpr int flags =
#if defined(MSG_NOSIGNAL)
      MSG_NOSIGNAL;
#else
      0;
#endif
  for (std::string_view part : {std::string_view(header), std::string_view(request.body)}) {
    while (!part.empty() && !deadline.expired()) {
      const ssize_t sent = send(fd, part.data(), part.size(), flags);
      if (sent > 0) part.remove_prefix(static_cast<size_t>(sent));
      else if (sent == 0 || !RetryIO() || !deadline.Wait(fd, POLLOUT)) return false;
    }
    if (!part.empty()) return false;
  }
  return true;
}

// The Hub host always sends a single HTTP/1.1 response with a Content-Length.
// Validate that framing before allocating the body. There is no redirect,
// transfer coding, proxy, compression, browser cookie jar or auth handler.
bool ParseHeaders(std::string_view header, size_t limit, size_t* length, HttpResponse* response) {
  constexpr std::string_view prefix = "HTTP/1.1 ";
  const size_t status_end = header.find("\r\n");
  if (!header.starts_with(prefix) || status_end < prefix.size() + 4 ||
      status_end == std::string_view::npos || header[prefix.size() + 3] != ' ') return false;
  const auto status = header.substr(prefix.size(), 3);
  const auto parsed = std::from_chars(status.data(), status.data() + status.size(), response->status);
  if (parsed.ec != std::errc{} || parsed.ptr != status.data() + status.size() ||
      response->status < 200 || response->status > 599 ||
      (response->status >= 300 && response->status <= 399)) return false;
  header.remove_prefix(status_end + 2);
  bool have_length = false;
  while (!header.empty()) {
    const size_t end = header.find("\r\n");
    if (end == std::string_view::npos) return false;
    const auto line = header.substr(0, end);
    if (line.empty()) return have_length && header.size() == 2;
    header.remove_prefix(end + 2);
    const size_t colon = line.find(':');
    if (colon == std::string_view::npos || !HeaderName(line.substr(0, colon))) return false;
    const std::string name = Lower(line.substr(0, colon));
    auto value = line.substr(colon + 1);
    while (!value.empty() && value.front() == ' ') value.remove_prefix(1);
    while (!value.empty() && value.back() == ' ') value.remove_suffix(1);
    if (!HeaderValue(value) || name == "transfer-encoding") return false;
    if (name == "content-length") {
      const auto size = std::from_chars(value.data(), value.data() + value.size(), *length);
      if (have_length || size.ec != std::errc{} || size.ptr != value.data() + value.size() ||
          *length > limit) return false;
      have_length = true;
    }
    if (!response->headers.emplace(name, value).second) return false;
  }
  return false;
}

ssize_t Receive(int fd, char* out, size_t capacity, const Deadline& deadline) {
  while (!deadline.expired()) {
    const ssize_t size = recv(fd, out, capacity, 0);
    if (size >= 0) return size;
    if (!RetryIO() || !deadline.Wait(fd, POLLIN)) break;
  }
  return -1;
}

HttpResponse Read(int fd, const HttpRequest& request, const Deadline& deadline) {
  std::array<char, 8192> bytes;
  std::string header;
  HttpResponse response;
  size_t length = 0;
  for (;;) {
    const ssize_t received = Receive(fd, bytes.data(), bytes.size(), deadline);
    if (received <= 0) return NoAnswer();
    const size_t search_from = header.size() > 3 ? header.size() - 3 : 0;
    header.append(bytes.data(), static_cast<size_t>(received));
    const size_t end = header.find("\r\n\r\n", search_from);
    if (end == std::string::npos) {
      if (header.size() >= kHeaderLimit) return NoAnswer();
      continue;
    }
    if (end + 4 > kHeaderLimit ||
        !ParseHeaders(std::string_view(header).substr(0, end + 4),
                      ResponseBodyLimit(request.target), &length, &response)) return NoAnswer();
    response.body.assign(header, end + 4, std::string::npos);
    break;
  }
  if (response.body.size() > length) return NoAnswer();
  while (response.body.size() < length) {
    const size_t wanted = std::min(bytes.size(), length - response.body.size());
    const ssize_t received = Receive(fd, bytes.data(), wanted, deadline);
    if (received <= 0) return NoAnswer();
    response.body.append(bytes.data(), static_cast<size_t>(received));
  }
  return deadline.expired() ? NoAnswer() : std::move(response);
}

}  // namespace

HttpResponse SendToDesktopHub(const DesktopHubRoute& route, const HttpRequest& request,
                              Clock::time_point pass_deadline, const std::atomic<bool>& cancelled,
                              bool allow_loopback) {
  const Deadline deadline(pass_deadline, cancelled);
  if (deadline.expired() || !DesktopHubRoute::Parse(route.Host(), route.port, allow_loopback)) {
    return NoAnswer();
  }
  const Socket socket;
  if (!Connect(socket.fd, route, deadline) || !Write(socket.fd, route, request, deadline)) {
    return NoAnswer();
  }
  return Read(socket.fd, request, deadline);
}

}  // namespace crescent::sync
