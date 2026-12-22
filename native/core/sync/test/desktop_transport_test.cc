// Copyright 2026 Crescent Authors. MIT License.
// The joining computer's transport (desktop_transport.h) against a loopback peer that answers as told: in pieces, not to the end, or never. It needs no crypto, so CMake runs it
// everywhere, Windows (Winsock) included. The framing it refuses and the interface binding are in desktop_replica_test.cc.
#include "native/core/sync/desktop_transport.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <future>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX  // (std::min below; windows.h, which winsock2.h brings, would make it a macro)
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
using namespace crescent::sync;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
using std::chrono::seconds;
int checks = 0;

#define CHECK_TEST(condition)                                             \
  do {                                                                    \
    ++checks;                                                             \
    if (!(condition)) {                                                   \
      std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #condition); \
      std::exit(1);                                                       \
    }                                                                     \
  } while (false)

#if defined(_WIN32)
using RawSocket = SOCKET;
bool IsSocket(RawSocket fd) { return fd != INVALID_SOCKET; }
void CloseRaw(RawSocket fd) { closesocket(fd); }
bool Readable(RawSocket fd, int wait_ms) {
  WSAPOLLFD ready{fd, POLLRDNORM, 0};
  return WSAPoll(&ready, 1, wait_ms) == 1;
}
constexpr int kSendFlags = 0;
#else
using RawSocket = int;
bool IsSocket(RawSocket fd) { return fd >= 0; }
void CloseRaw(RawSocket fd) { close(fd); }
bool Readable(RawSocket fd, int wait_ms) {
  pollfd ready{fd, POLLIN, 0};
  return poll(&ready, 1, wait_ms) == 1;
}
#if defined(MSG_NOSIGNAL)
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif
#endif

struct Listener {
  Listener() {
    fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK_TEST(IsSocket(fd));
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK_TEST(bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0);
    CHECK_TEST(listen(fd, 1) == 0);
    socklen_t size = sizeof(local);
    CHECK_TEST(getsockname(fd, reinterpret_cast<sockaddr*>(&local), &size) == 0);
    route = DesktopHubRoute::Parse("127.0.0.1", ntohs(local.sin_port), true);
    CHECK_TEST(route.has_value());
  }
  ~Listener() { CloseRaw(fd); }

  // The connection, with the request's header already read.
  RawSocket Accept() const {
    CHECK_TEST(Readable(fd, 2000));
    const RawSocket peer = accept(fd, nullptr, nullptr);
    CHECK_TEST(IsSocket(peer));
    std::string received;
    char buffer[512];
    while (received.find("\r\n\r\n") == std::string::npos) {
      CHECK_TEST(Readable(peer, 2000));
      const auto size = recv(peer, buffer, sizeof(buffer), 0);
      CHECK_TEST(size > 0);
      received.append(buffer, static_cast<size_t>(size));
    }
    return peer;
  }

  RawSocket fd{};
  std::optional<DesktopHubRoute> route;
};

void Say(RawSocket peer, const std::string& text, size_t piece, milliseconds pause) {
  for (size_t at = 0; at < text.size(); at += piece) {
    const size_t size = std::min(piece, text.size() - at);
    CHECK_TEST(send(peer, text.data() + at, static_cast<int>(size), kSendFlags) == static_cast<int>(size));
    if (pause.count() != 0) std::this_thread::sleep_for(pause);
  }
}

HttpRequest Get() {
  HttpRequest request;
  request.method = "GET";
  request.target = "/v2/ops";
  return request;
}

struct Answer {
  HttpResponse response;
  Clock::duration took;
};

// One request to a peer that does `serve` once the request has arrived.
Answer Ask(const HttpRequest& request, const std::function<void(RawSocket, std::atomic<bool>&)>& serve, Clock::duration budget = seconds(3)) {
  const Listener listener;
  std::atomic<bool> cancelled(false);
  const auto start = Clock::now();
  auto waiting = std::async(std::launch::async, [&] {
    HttpResponse response = SendToDesktopHub(*listener.route, request, start + budget, cancelled, true);
    return Answer{std::move(response), Clock::now() - start};
  });
  const RawSocket peer = listener.Accept();
  serve(peer, cancelled);
  Answer answer = waiting.get();
  CloseRaw(peer);
  return answer;
}

void ShortReads() {
  const std::string body = R"({"head":0,"entries":[]})";
  const std::string text = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  const Answer pieces = Ask(Get(), [&](RawSocket peer, std::atomic<bool>&) { Say(peer, text, 3, milliseconds(2)); });
  CHECK_TEST(pieces.response.status == 200 && pieces.response.body == body);
  CHECK_TEST(pieces.response.headers.at("content-type") == "application/json");

  const std::string large(300 * 1000, 'x');
  const Answer whole = Ask(Get(), [&](RawSocket peer, std::atomic<bool>&) {
    Say(peer, "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(large.size()) + "\r\n\r\n", 4096, milliseconds(0));
    Say(peer, large, 7001, milliseconds(0));
  });
  CHECK_TEST(whole.response.status == 200 && whole.response.body == large);
}

void AnswersThatDoNotFinish() {
  // Closed before anything, and closed in the middle of the body: no answer, and at once.
  const Answer nothing = Ask(Get(), [](RawSocket peer, std::atomic<bool>&) {
#if defined(_WIN32)
    shutdown(peer, SD_SEND);
#else
    shutdown(peer, SHUT_WR);
#endif
  });
  CHECK_TEST(nothing.response.status == 0 && nothing.took < seconds(2));
  const Answer short_body = Ask(Get(), [](RawSocket peer, std::atomic<bool>&) {
    Say(peer, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhalf", 4096, milliseconds(0));
#if defined(_WIN32)
    shutdown(peer, SD_SEND);
#else
    shutdown(peer, SHUT_WR);
#endif
  });
  CHECK_TEST(short_body.response.status == 0 && short_body.took < seconds(2));

  // A peer that never answers: the request's own four seconds end it, though the pass has twenty.
  const Answer silent = Ask(Get(), [](RawSocket, std::atomic<bool>&) {}, seconds(20));
  CHECK_TEST(silent.response.status == 0 && silent.took >= milliseconds(3900) && silent.took < seconds(8));
  // ... and the pass's end comes first when it is nearer.
  const Answer pass = Ask(Get(), [](RawSocket, std::atomic<bool>&) {}, milliseconds(300));
  CHECK_TEST(pass.response.status == 0 && pass.took >= milliseconds(290) && pass.took < seconds(2));
  // Cancelled in the middle of the body.
  const Answer stopped = Ask(Get(), [](RawSocket peer, std::atomic<bool>& cancelled) {
    Say(peer, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhalf", 4096, milliseconds(0));
    std::this_thread::sleep_for(milliseconds(100));
    cancelled = true;
  }, seconds(20));
  CHECK_TEST(stopped.response.status == 0 && stopped.took < seconds(2));

  // A request too large for the socket's buffers, to a peer that reads none of the body.
  HttpRequest upload;
  upload.method = "POST";
  upload.target = "/v2/blob/test";
  upload.body.assign(8 * 1024 * 1024, 'x');
  const Answer unread = Ask(upload, [](RawSocket, std::atomic<bool>&) {}, milliseconds(500));
  CHECK_TEST(unread.response.status == 0 && unread.took < seconds(3));
}

void NothingListens() {
  std::optional<DesktopHubRoute> route;
  {
    const Listener gone;
    route = gone.route;
  }
  const std::atomic<bool> cancelled(false);
  const auto start = Clock::now();
  CHECK_TEST(SendToDesktopHub(*route, Get(), start + seconds(3), cancelled, true).status == 0);
  CHECK_TEST(Clock::now() - start < seconds(6));
  // Loopback is refused unless the caller says so, and a cancelled pass opens nothing.
  CHECK_TEST(SendToDesktopHub(*route, Get(), Clock::now() + seconds(3), cancelled).status == 0);
  const std::atomic<bool> already(true);
  CHECK_TEST(SendToDesktopHub(*route, Get(), Clock::now() + seconds(3), already, true).status == 0);
}
}  // namespace

int main() {
#if defined(_WIN32)
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
#endif
  ShortReads();
  AnswersThatDoNotFinish();
  NothingListens();
  std::printf("%d checks, 0 failures\n", checks);
}
