// Copyright 2026 Crescent Authors. MIT License.
// SyncHttpHost over real sockets on 127.0.0.1: what it serves, held requests, one handler call at a time, and what it refuses before the handler sees it
// (ambiguous framing, oversized headers and bodies, slow clients, too many connections), with a plain blocking client that sends exactly the bytes a test names.
// Synthetic requests only.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "crescent/sync_http_host.h"

namespace {

using crescent::SyncHttpHost;
using crescent::SyncHttpLimits;
using crescent::sync::HttpRequest;
using crescent::sync::HttpResponse;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Reply {
  int status = 0;        // 0: no answer (the connection closed or timed out first)
  std::string head;      // status line and headers
  std::string body;
  bool closed = false;   // the server closed the connection
  int64_t elapsed_ms = 0;
};

int Connect(int port) {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
  if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
    close(fd);
    return -1;
  }
#ifdef SO_NOSIGPIPE
  const int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);  // macOS: a client that writes to a connection the server closed is not killed (main ignores SIGPIPE elsewhere)
#endif
  return fd;
}

void SendAll(int fd, const std::string& bytes) {
  size_t sent = 0;
  while (sent < bytes.size()) {
    const std::string_view rest = std::string_view(bytes).substr(sent);
    const ssize_t n = send(fd, rest.data(), rest.size(), 0);
    if (n <= 0) {
      return;  // the server may have answered and closed already: the reply is still read
    }
    sent += static_cast<size_t>(n);
  }
}

// Reads until the answer is complete (its Content-Length is in), or until the server closes if `wait_for_close`, or until `timeout_ms` passes without data.
Reply ReadReply(int fd, int timeout_ms, bool wait_for_close = false) {
  Reply reply;
  const int64_t start = NowMs();
  std::string raw;
  char buffer[65536];
  for (;;) {
    pollfd p{fd, POLLIN, 0};
    const int ready = poll(&p, 1, timeout_ms);
    if (ready <= 0) {
      break;
    }
    const ssize_t n = recv(fd, buffer, sizeof buffer, 0);
    if (n <= 0) {
      reply.closed = true;
      break;
    }
    raw.append(buffer, static_cast<size_t>(n));
    if (!wait_for_close) {
      const size_t head_end = raw.find("\r\n\r\n");
      const size_t cl = raw.find("Content-Length: ");
      if (head_end != std::string::npos && cl != std::string::npos && cl < head_end &&
          raw.size() >= head_end + 4 + static_cast<size_t>(std::stoll(raw.substr(cl + 16, 20)))) {
        break;
      }
    }
  }
  reply.elapsed_ms = NowMs() - start;
  const size_t end = raw.find("\r\n\r\n");
  if (end != std::string::npos) {
    reply.head = raw.substr(0, end);
    reply.body = raw.substr(end + 4);
    if (raw.compare(0, 9, "HTTP/1.1 ") == 0) {
      reply.status = std::stoi(raw.substr(9, 3));
    }
  }
  return reply;
}

Reply Exchange(int port, const std::string& raw, int timeout_ms = 4000, bool wait_for_close = false) {
  const int fd = Connect(port);
  if (fd < 0) {
    return Reply();
  }
  SendAll(fd, raw);
  Reply reply = ReadReply(fd, timeout_ms, wait_for_close);
  close(fd);
  return reply;
}

std::string Req(const std::string& method, const std::string& target, const std::string& extra_headers = "", const std::string& body = "") {
  std::string out = method + " " + target + " HTTP/1.1\r\nHost: x\r\n" + extra_headers;
  if (!body.empty() || method == "POST" || method == "PUT") {
    out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  }
  return out + "\r\n" + body;
}

// The handler under test.
struct Probe {
  std::atomic<int> calls{0};
  std::atomic<int> hold_polls{0};
  std::atomic<int> forever_polls{0};
  std::atomic<bool> hold_saw_continuation{false};
  std::atomic<bool> release{false};
  std::atomic<int> inside{0};
  std::atomic<int> max_inside{0};
  std::atomic<int> concurrent_bodies{0};

  HttpResponse Handle(const HttpRequest& r, bool continuation) {
    const int now_inside = ++inside;
    int seen = max_inside.load();
    while (now_inside > seen && !max_inside.compare_exchange_weak(seen, now_inside)) {
    }
    ++calls;
    HttpResponse res;
    res.status = 200;
    const std::string path = r.target.substr(0, r.target.find('?'));
    if (path == "/echo") {
      res.headers["X-Reply"] = "ok";
      res.headers["Content-Type"] = "text/plain";
      auto it = r.headers.find("x-test");
      res.body = r.method + " " + r.target + " " + std::to_string(r.body.size()) + " " + (it == r.headers.end() ? "-" : it->second);
    } else if (path == "/hold") {
      ++hold_polls;
      if (continuation) {
        hold_saw_continuation = true;
      }
      if (release) {
        res.body = "released";
      } else {
        res.wait_ms = 5000;
      }
    } else if (path == "/forever") {
      if (continuation) {
        ++forever_polls;
      }
      res.wait_ms = 300;
    } else if (path == "/big") {
      res.body.assign(3 * 1024 * 1024, 'b');
      res.body[1000] = 'X';
    } else if (path == "/v2/snapshot") {
      res.body = std::to_string(r.body.size());
    } else if (path == "/inject") {
      res.headers["X-Bad"] = "a\r\nInjected: 1";
      res.headers["Content-Length"] = "3";
      res.headers["Connection"] = "keep-alive";
      res.headers["X-Good"] = "yes";
      res.body = "hello";
    } else if (path == "/slow") {
      std::this_thread::sleep_for(std::chrono::milliseconds(3));
      res.body = "slow";
    } else {
      res.status = 404;
    }
    --inside;
    return res;
  }
};

SyncHttpLimits TestLimits() {
  SyncHttpLimits limits;
  limits.header_timeout = base::Milliseconds(500);
  limits.body_timeout = base::Milliseconds(600);
  limits.max_large_bodies = 2;
  limits.min_body_rate = 5 * 1024 * 1024;  // a 5 MiB body gets its 600 ms and one second more
  limits.write_timeout = base::Seconds(5);
  limits.poll_interval = base::Milliseconds(20);
  limits.max_connections = 4;
  return limits;
}

size_t Limit(const std::string&, const std::string& target) {
  return target.compare(0, 12, "/v2/snapshot") == 0 ? 48u * 1024 * 1024 : 1024u * 1024;
}

SyncHttpLimits RoomyLimits() {
  SyncHttpLimits limits = TestLimits();
  limits.max_connections = 64;
  return limits;
}

struct Harness {
  Probe probe;
  SyncHttpHost host;
  int port;
  explicit Harness(SyncHttpLimits limits = TestLimits())
      : host([this](const HttpRequest& r, bool c) { return probe.Handle(r, c); }, &Limit, limits), port(host.Start("127.0.0.1", 0)) {}
};

void Serving() {
  Harness h;
  Check(h.port > 0, "the host binds an ephemeral port");
  Reply r = Exchange(h.port, Req("POST", "/echo?a=1", "X-TEST: Value\r\n", std::string(1024, 'q')), 4000, /*wait_for_close=*/true);
  Check(r.status == 200 && r.body == "POST /echo?a=1 1024 Value", "a POST with a body, the header name in lower case: " + r.body);
  Check(r.head.find("X-Reply: ok") != std::string::npos && r.head.find("Content-Type: text/plain") != std::string::npos, "the handler's headers are sent");
  Check(r.head.find("Content-Length: " + std::to_string(r.body.size())) != std::string::npos && r.head.find("Connection: close") != std::string::npos, "framing: Content-Length and Connection: close");
  Check(r.closed, "one request per connection: the server closes");
  r = Exchange(h.port, "GET /echo HTTP/1.0\r\n\r\n");
  Check(r.status == 200 && r.body == "GET /echo 0 -", "an HTTP/1.0 request with no headers");
  r = Exchange(h.port, Req("GET", "/nothing"));
  Check(r.status == 404, "the handler's status is the answer's");
  r = Exchange(h.port, Req("GET", "/big"));
  Check(r.status == 200 && r.body.size() == 3 * 1024 * 1024 && r.body[1000] == 'X' && r.body[1001] == 'b', "a 3 MiB answer arrives whole");
  r = Exchange(h.port, Req("GET", "/inject"));
  Check(r.status == 200 && r.body == "hello", "the injection test answer is whole");
  Check(r.head.find("Injected") == std::string::npos && r.head.find("X-Bad") == std::string::npos, "a handler header that would split the answer is dropped");
  Check(r.head.find("Content-Length: 5") != std::string::npos && r.head.find("Content-Length: 3") == std::string::npos && r.head.find("keep-alive") == std::string::npos &&
            r.head.find("X-Good: yes") != std::string::npos,
        "the host sets the framing itself, and good headers still go out");
  r = Exchange(h.port, Req("GET", "/echo") + Req("GET", "/echo?second"), 4000, /*wait_for_close=*/true);
  Check(r.status == 200 && r.body == "GET /echo 0 -" && r.closed, "a pipelined second request is not served: one answer, then close");
}

void Strictness() {
  Harness h;
  struct Case { const char* name; std::string raw; int status; };
  const std::vector<Case> cases = {
      {"a repeated header", "GET /echo HTTP/1.1\r\nX-Test: a\r\nX-Test: b\r\n\r\n", 400},
      {"a repeated header in other case", "GET /echo HTTP/1.1\r\nX-Test: a\r\nx-test: b\r\n\r\n", 400},
      {"two Content-Length headers", "POST /echo HTTP/1.1\r\nContent-Length: 3\r\nContent-Length: 3\r\n\r\nabc", 400},
      {"chunked", "POST /echo HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 501},
      {"chunked with a length", "POST /echo HTTP/1.1\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\nabc", 501},
      {"Expect", "POST /echo HTTP/1.1\r\nExpect: 100-continue\r\nContent-Length: 3\r\n\r\n", 417},
      {"a bare LF in a header value", "GET /echo HTTP/1.1\r\nX-A: b\nInjected: 1\r\n\r\n", 400},
      {"a bare CR in a header value", "GET /echo HTTP/1.1\r\nX-A: b\rInjected: 1\r\n\r\n", 400},
      {"a folded header", "GET /echo HTTP/1.1\r\nX-A: b\r\n  continued\r\n\r\n", 400},
      {"a header line without a colon", "GET /echo HTTP/1.1\r\nnonsense\r\n\r\n", 400},
      {"a header with no name", "GET /echo HTTP/1.1\r\n: value\r\n\r\n", 400},
      {"a space in a header name", "GET /echo HTTP/1.1\r\nX A: b\r\n\r\n", 400},
      {"a control character in a value", std::string("GET /echo HTTP/1.1\r\nX-A: b\x01" "c\r\n\r\n"), 400},
      {"a NUL in a value", std::string("GET /echo HTTP/1.1\r\nX-A: b") + std::string(1, '\0') + "c\r\n\r\n", 400},
      {"a target without a slash", "GET echo HTTP/1.1\r\n\r\n", 400},
      {"a lower-case method", "get /echo HTTP/1.1\r\n\r\n", 400},
      {"an unknown version", "GET /echo HTTP/2.0\r\n\r\n", 400},
      {"HTTP/0.9", "GET /echo\r\n\r\n", 400},
      {"a space in the target", "GET /a b HTTP/1.1\r\n\r\n", 400},
      {"a very long target", "GET /" + std::string(3000, 'a') + " HTTP/1.1\r\n\r\n", 400},
      {"a negative length", "POST /echo HTTP/1.1\r\nContent-Length: -1\r\n\r\n", 400},
      {"an exponent length", "POST /echo HTTP/1.1\r\nContent-Length: 1e3\r\n\r\n", 400},
      {"a hex length", "POST /echo HTTP/1.1\r\nContent-Length: 0x10\r\n\r\n", 400},
      {"a length with a sign", "POST /echo HTTP/1.1\r\nContent-Length: +3\r\n\r\nabc", 400},
      {"an empty length", "POST /echo HTTP/1.1\r\nContent-Length:\r\n\r\n", 400},
      {"a 14 digit length", "POST /echo HTTP/1.1\r\nContent-Length: 99999999999999\r\n\r\n", 400},
      {"a header value of 20 KiB", "GET /echo HTTP/1.1\r\nX-A: " + std::string(20 * 1024, 'v') + "\r\n\r\n", 431},
      {"headers that never end", "GET /echo HTTP/1.1\r\nX-A: " + std::string(20 * 1024, 'v'), 431},
      {"65 headers", [] { std::string s = "GET /echo HTTP/1.1\r\n"; for (int i = 0; i < 65; ++i) s += "X-" + std::to_string(i) + ": v\r\n"; return s + "\r\n"; }(), 431},
      {"a body one byte over 1 MiB, declared only", "POST /echo HTTP/1.1\r\nContent-Length: 1048577\r\n\r\n", 413},
      {"a snapshot over 48 MiB, declared only", "PUT /v2/snapshot HTTP/1.1\r\nContent-Length: 50331649\r\n\r\n", 413},
      {"a huge length on the snapshot route", "PUT /v2/snapshot HTTP/1.1\r\nContent-Length: 999999999999\r\n\r\n", 413},
      {"a huge length", "POST /echo HTTP/1.1\r\nContent-Length: 4294967296\r\n\r\n", 413},
  };
  for (const Case& c : cases) {
    const int before = h.probe.calls;
    const Reply r = Exchange(h.port, c.raw);
    Check(r.status == c.status, std::string(c.name) + ": status " + std::to_string(r.status) + ", wanted " + std::to_string(c.status));
    Check(h.probe.calls == before, std::string(c.name) + ": the handler never saw it");
    Check(r.body.find("\"ok\":false") != std::string::npos, std::string(c.name) + ": the refusal is a JSON error");
  }
  const Reply r = Exchange(h.port, "POST /echo HTTP/1.1\r\nContent-Length: 1048577\r\n\r\n");
  Check(r.body.find("TOO_LARGE") != std::string::npos && r.elapsed_ms < 1500, "413 comes at once (" + std::to_string(r.elapsed_ms) + " ms), before any body is sent");
  Check(Exchange(h.port, Req("GET", "/echo")).status == 200, "after all of that the host still serves");
}

void BodyLimits() {
  Harness h;
  Reply r = Exchange(h.port, Req("POST", "/echo", "", std::string(1024 * 1024, 'm')));
  Check(r.status == 200 && r.body == "POST /echo 1048576 -", "a body of exactly 1 MiB is accepted");
  r = Exchange(h.port, Req("PUT", "/v2/snapshot", "", std::string(5 * 1024 * 1024, 's')), 10000);
  Check(r.status == 200 && r.body == "5242880", "a 5 MiB snapshot is accepted on its route: " + r.body);
  r = Exchange(h.port, Req("PUT", "/v2/snapshot", "", std::string()), 4000);
  Check(r.status == 200 && r.body == "0", "an empty body");
  // The body is shorter than declared and the client stops: the body deadline answers 408, and the handler never ran.
  const int before = h.probe.calls;
  r = Exchange(h.port, "POST /echo HTTP/1.1\r\nContent-Length: 10\r\n\r\nabc");
  Check(r.status == 408 && h.probe.calls == before, "a body that stops short is a 408");
  // More bytes than declared are not part of the request.
  r = Exchange(h.port, "POST /echo HTTP/1.1\r\nContent-Length: 3\r\n\r\nabcdefgh");
  Check(r.status == 200 && r.body == "POST /echo 3 -", "bytes past the declared length are ignored");
}

void LargeBodySlots() {
  Harness h(RoomyLimits());  // two large bodies at once
  const std::string head = "PUT /v2/snapshot HTTP/1.1\r\nContent-Length: 5242880\r\n\r\n";
  const int first = Connect(h.port);
  const int second = Connect(h.port);
  SendAll(first, head + std::string(1000, 'a'));
  SendAll(second, head + std::string(1000, 'a'));
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  const int64_t before = h.probe.calls;
  Reply third = Exchange(h.port, head, 2000);
  Check(third.status == 503 && third.body.find("BUSY") != std::string::npos && third.elapsed_ms < 500, "a third large body is refused at once with 503 BUSY (" + std::to_string(third.elapsed_ms) + " ms)");
  Check(Exchange(h.port, Req("POST", "/echo", "", std::string(1024 * 1024, 'o'))).status == 200, "an ordinary 1 MiB body is not counted as large");
  close(first);  // a slot frees when its client goes
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  const Reply fourth = Exchange(h.port, Req("PUT", "/v2/snapshot", "", std::string(2 * 1024 * 1024, 'b')), 8000);
  Check(fourth.status == 200 && fourth.body == "2097152", "and the freed slot takes the next snapshot: " + fourth.body);
  Check(h.probe.calls == before + 2, "only the two complete requests reached the handler");
  // A body that comes slower than min_body_rate is cut off, and its slot is freed: second is still open with 1000 bytes of 5 MiB sent.
  const Reply cut = ReadReply(second, 6000);
  Check(cut.status == 408, "a large body that does not arrive is answered 408 once its time is up (" + std::to_string(cut.elapsed_ms) + " ms)");
  close(second);
}

void SlowClients() {
  Harness h;
  Reply r = Exchange(h.port, "GET /echo HTTP/1.1\r\nX-A: b", 4000, /*wait_for_close=*/true);
  Check(r.status == 408 && r.closed && r.elapsed_ms >= 400 && r.elapsed_ms < 3000, "headers that stall are answered 408 after the header deadline (" + std::to_string(r.elapsed_ms) + " ms)");
  r = Exchange(h.port, "");
  Check(r.status == 408, "a connection that sends nothing is answered 408 and closed");
  // A client that dribbles one header byte at a time never gets past the overall header deadline.
  const int fd = Connect(h.port);
  const int64_t start = NowMs();
  std::string raw = "GET /echo HTTP/1.1\r\nX-A: ";
  for (size_t i = 0; i < raw.size() && NowMs() - start < 1500; ++i) {
    SendAll(fd, raw.substr(i, 1));
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
  }
  const Reply dribble = ReadReply(fd, 2000);
  close(fd);
  Check(dribble.status == 408, "a byte-at-a-time client is cut off by the deadline, not given more time for each byte");
}

void HeldRequests() {
  Harness h;
  Reply held;
  std::thread client([&] { held = Exchange(h.port, Req("GET", "/hold"), 10000); });
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  const Reply other = Exchange(h.port, Req("GET", "/echo"), 4000);
  Check(other.status == 200 && other.elapsed_ms < 500, "a held request does not block another connection (" + std::to_string(other.elapsed_ms) + " ms)");
  Check(h.probe.hold_polls >= 3, "the host asks the handler again while the request is held (" + std::to_string(h.probe.hold_polls.load()) + " asks)");
  h.probe.release = true;
  client.join();
  Check(held.status == 200 && held.body == "released" && h.probe.hold_saw_continuation, "released: the held request is answered, and the re-asks were marked as continuations");
  Check(held.elapsed_ms < 1500, "and without waiting out wait_ms");

  const Reply timed_out = Exchange(h.port, Req("GET", "/forever"), 4000);
  Check(timed_out.status == 200 && timed_out.body.empty() && timed_out.elapsed_ms >= 250 && timed_out.elapsed_ms < 1500 && h.probe.forever_polls >= 3,
        "a request that is never answered gets what the handler has once wait_ms is over (" + std::to_string(timed_out.elapsed_ms) + " ms)");

  // The client gives up while its request is held: the host stops asking.
  h.probe.release = false;
  const int fd = Connect(h.port);
  SendAll(fd, Req("GET", "/hold"));
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  close(fd);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  const int polls = h.probe.hold_polls;
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  Check(h.probe.hold_polls == polls, "a held request whose client has gone is dropped: no more asks");
}

void OneHandlerCallAtATime() {
  Harness h(RoomyLimits());
  std::vector<std::thread> clients;
  std::atomic<int> ok{0};
  for (int t = 0; t < 8; ++t) {
    clients.emplace_back([&] {
      for (int i = 0; i < 10; ++i) {
        if (Exchange(h.port, Req("GET", "/slow")).status == 200) {
          ++ok;
        }
      }
    });
  }
  for (std::thread& t : clients) {
    t.join();
  }
  Check(ok == 80, "80 requests from 8 clients are all answered (" + std::to_string(ok.load()) + ")");
  Check(h.probe.max_inside == 1, "the handler never ran on two requests at once (max " + std::to_string(h.probe.max_inside.load()) + ")");
}

void ConnectionCap() {
  Harness h;  // max_connections = 4
  std::vector<int> idle;
  for (int i = 0; i < 4; ++i) {
    idle.push_back(Connect(h.port));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const int fifth = Connect(h.port);
  const Reply refused = ReadReply(fifth, 300);
  close(fifth);
  Check(refused.closed && refused.status == 0 && refused.elapsed_ms < 280, "a fifth connection is closed at once");
  for (int fd : idle) {
    close(fd);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  Check(Exchange(h.port, Req("GET", "/echo")).status == 200, "and when the others are gone, a new one is served");
}

void PeerFilter() {
  std::atomic<int> asked{0};
  std::atomic<bool> allow{false};
  SyncHttpLimits limits = RoomyLimits();
  limits.peer_filter = [&](const net::IPAddress& peer) {
    ++asked;
    return allow.load() && peer.IsIPv4();
  };
  Harness h(limits);
  const Reply refused = Exchange(h.port, Req("GET", "/echo"), 1000);
  Check(refused.status == 0 && refused.closed && h.probe.calls == 0 && asked >= 1, "a peer the filter refuses is closed before a byte is read, and the handler never sees it");
  allow = true;
  const Reply served = Exchange(h.port, Req("GET", "/echo"));
  Check(served.status == 200 && h.probe.calls == 1, "and one it accepts is served");
  Check(Exchange(h.port, Req("GET", "/echo")).status == 200, "the filter is asked for each connection, not once");
  allow = false;
  Check(Exchange(h.port, Req("GET", "/echo"), 1000).status == 0, "and its answer can change");
}

void StartAndStop() {
  Probe probe;
  auto make = [&] { return std::make_unique<SyncHttpHost>([&](const HttpRequest& r, bool c) { return probe.Handle(r, c); }, &Limit, TestLimits()); };
  Check(make()->Start("not an address", 0) == -1, "an address that is not an IPv4 literal is refused");
  Check(make()->Start("::1", 0) == -1, "an IPv6 literal is refused (IPv4 only for now)");
  Check(make()->Start("127.0.0.1", 70000) == -1, "a port out of range is refused");
  auto first = make();
  const int port = first->Start("127.0.0.1", 0);
  Check(port > 0 && first->port() == port && first->task_runner(), "started");
  auto second = make();
  Check(second->Start("127.0.0.1", port) == -1, "a port that is taken is refused");
  Check(first->Start("127.0.0.1", 0) == -1, "a host that is running does not start twice");

  // Stop with a held request and an idle connection open: it returns promptly and both clients see the close.
  const int idle = Connect(port);
  const int held = Connect(port);
  SendAll(held, Req("GET", "/hold"));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const int64_t start = NowMs();
  first->Stop();
  Check(NowMs() - start < 2000, "stop returns promptly with connections open (" + std::to_string(NowMs() - start) + " ms)");
  Check(ReadReply(idle, 500).closed && ReadReply(held, 500).closed, "and the connections are closed");
  close(idle);
  close(held);
  Check(first->port() == -1 && !first->task_runner(), "a stopped host has no port and no thread");
  first->Stop();  // twice is fine
  first.reset();
  auto again = make();
  Check(again->Start("127.0.0.1", port) == port, "the port can be bound again right after a stop");
  Check(Exchange(port, Req("GET", "/echo")).status == 200, "and serves");
  // A host object is reusable: a failed start leaves it startable, and so does a stop.
  Check(second->Start("127.0.0.1", port) == -1 && second->task_runner() == nullptr, "a start that failed (the port is taken) leaves no thread behind");
  again->Stop();
  const int retry = second->Start("127.0.0.1", port);
  Check(retry == port && Exchange(port, Req("GET", "/echo")).status == 200, "and the same object starts when the port is free again");
  second->Stop();
  const int restarted = second->Start("127.0.0.1", 0);
  Check(restarted > 0 && Exchange(restarted, Req("GET", "/echo")).status == 200, "and again after a stop");
}

void Hammering() {
  Harness h(RoomyLimits());
  std::vector<std::thread> clients;
  std::atomic<int> answered{0};
  for (int t = 0; t < 6; ++t) {
    clients.emplace_back([&, t] {
      for (int i = 0; i < 25; ++i) {
        std::string raw;
        switch ((t + i) % 5) {
          case 0: raw = "GARBAGE\r\n\r\n"; break;
          case 1: raw = "GET /echo HTTP/1.1\r\nX-A: b"; break;
          case 2: raw = std::string("\x16\x03\x01\x02\x00\x01\x00\x01\xfc\x03\x03", 11); break;
          case 3: raw = "POST /echo HTTP/1.1\r\nContent-Length: 5000000\r\n\r\n"; break;
          default: raw = Req("GET", "/echo"); break;
        }
        const int fd = Connect(h.port);
        if (fd < 0) {
          continue;
        }
        SendAll(fd, raw);
        if (ReadReply(fd, i % 5 == 1 ? 700 : 300).status != 0) {
          ++answered;
        }
        close(fd);
      }
    });
  }
  for (std::thread& t : clients) {
    t.join();
  }
  Check(answered > 100, "a mix of garbage, stalls and good requests from 6 clients is answered, not hung (" + std::to_string(answered.load()) + " answers)");
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  Check(Exchange(h.port, Req("GET", "/echo")).status == 200, "and the host is still serving afterwards");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  signal(SIGPIPE, SIG_IGN);
  Serving();
  Strictness();
  BodyLimits();
  LargeBodySlots();
  SlowClients();
  HeldRequests();
  OneHandlerCallAtATime();
  ConnectionCap();
  PeerFilter();
  StartAndStop();
  Hammering();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
