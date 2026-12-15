// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/tools/http.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <sstream>

namespace crescent::sync::tools {
namespace {

std::string Lower(std::string s) { for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
const char* Reason(int status) {
  switch (status) {
    case 200: return "OK"; case 400: return "Bad Request"; case 401: return "Unauthorized"; case 403: return "Forbidden"; case 404: return "Not Found";
    case 409: return "Conflict"; case 410: return "Gone"; case 413: return "Payload Too Large"; case 426: return "Upgrade Required"; case 429: return "Too Many Requests";
    case 503: return "Service Unavailable"; default: return "Status";
  }
}
// Reads a whole request or answer (headers and the Content-Length body). With `too_large`, one whose declared body is over the limit is refused
// once its headers are in, before its body is read: `body_limit`, else (a request) its route's (RequestBodyLimit, SPEC 10).
bool ReadAll(int fd, std::string* out, size_t max, int timeout_ms, bool* too_large, size_t body_limit = 0) {
  char buffer[16384];
  for (;;) {
    pollfd p{fd, POLLIN, 0};
    const int ready = poll(&p, 1, timeout_ms);
    if (ready <= 0) return false;
    const ssize_t n = recv(fd, buffer, sizeof buffer, 0);
    if (n < 0) return false;
    if (n == 0) return true;
    out->append(buffer, static_cast<size_t>(n));
    if (out->size() > max) return false;
    // stop when the headers and the whole Content-Length body are in
    const size_t end = out->find("\r\n\r\n");
    if (end != std::string::npos) {
      size_t length = 0;
      const std::string head = Lower(out->substr(0, end));
      const size_t cl = head.find("content-length:");
      if (cl != std::string::npos) length = static_cast<size_t>(std::strtoull(head.c_str() + cl + 15, nullptr, 10));
      if (too_large) {
        const size_t space = head.find(' ');
        const std::string target = space == std::string::npos ? std::string() : out->substr(space + 1, out->find(' ', space + 1) - space - 1);
        if (length > (body_limit ? body_limit : RequestBodyLimit(target))) {
          *too_large = true;
          return false;
        }
      }
      if (out->size() >= end + 4 + length) return true;
    }
  }
}
bool Parse(const std::string& raw, bool is_request, HttpRequest* req, HttpResponse* res) {
  const size_t end = raw.find("\r\n\r\n");
  if (end == std::string::npos) return false;
  std::istringstream head(raw.substr(0, end));
  std::string first;
  std::getline(head, first);
  if (!first.empty() && first.back() == '\r') first.pop_back();
  std::map<std::string, std::string> headers;
  std::string line;
  while (std::getline(head, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t colon = line.find(':');
    if (colon == std::string::npos) continue;
    std::string value = line.substr(colon + 1);
    while (!value.empty() && value.front() == ' ') value.erase(value.begin());
    headers[colon == 0 ? std::string() : line.substr(0, colon)] = value;
  }
  size_t length = 0;
  for (const auto& kv : headers) if (Lower(kv.first) == "content-length") length = static_cast<size_t>(std::strtoull(kv.second.c_str(), nullptr, 10));
  if (raw.size() < end + 4 + length) return false;
  const std::string body = raw.substr(end + 4, length);
  if (is_request) {
    std::istringstream l(first);
    l >> req->method >> req->target;
    for (const auto& kv : headers) req->headers[Lower(kv.first)] = kv.second;
    req->body = body;
  } else {
    std::istringstream l(first);
    std::string version;
    l >> version >> res->status;
    for (const auto& kv : headers) res->headers[kv.first] = kv.second;
    res->body = body;
  }
  return true;
}
void WriteAll(int fd, const std::string& data) {
  size_t sent = 0;
  while (sent < data.size()) {
    const ssize_t n = send(fd, data.data() + sent, data.size() - sent, 0);
    if (n <= 0) return;
    sent += static_cast<size_t>(n);
  }
}

}  // namespace

int HttpServer::Start(const std::string& host, int port, Handler handler) {
  handler_ = std::move(handler);
  fd_ = socket(AF_INET, SOCK_STREAM, 0);
  if (fd_ < 0) return -1;
  int one = 1;
  setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1 || bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(fd_, 16) != 0) { close(fd_); fd_ = -1; return -1; }
  socklen_t len = sizeof addr;
  getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len);
  port_ = ntohs(addr.sin_port);
  stop_ = false;
  thread_ = std::thread([this] { Run(); });
  return port_;
}

void HttpServer::Stop() {
  stop_ = true;
  if (fd_ >= 0) { shutdown(fd_, SHUT_RDWR); close(fd_); fd_ = -1; }
  if (thread_.joinable()) thread_.join();
}

void HttpServer::Run() {
  while (!stop_) {
    pollfd p{fd_, POLLIN, 0};
    if (poll(&p, 1, 100) <= 0) continue;
    sockaddr_in from{};
    socklen_t from_size = sizeof(from);
    const int client = accept(fd_, reinterpret_cast<sockaddr*>(&from), &from_size);
    if (client < 0) continue;
    char from_text[INET_ADDRSTRLEN] = "";
    const bool known_peer = from_size >= sizeof(from) && from.sin_family == AF_INET && inet_ntop(AF_INET, &from.sin_addr, from_text, sizeof(from_text)) != nullptr;
    std::string raw;
    HttpRequest request;
    HttpResponse response;
    bool too_large = false;
    if (ReadAll(client, &raw, 64 * 1024 * 1024, 5000, &too_large) && Parse(raw, true, &request, nullptr)) {
      if (known_peer) request.peer = from_text;
      response = handler_(request, false);
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(response.wait_ms);
      while (response.wait_ms > 0 && !stop_ && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        HttpResponse again = handler_(request, true);
        if (again.wait_ms == 0) { response = again; break; }
      }
      if (response.wait_ms > 0) response.wait_ms = 0;  // timed out: answer with what we have
    } else if (too_large) {
      response.status = 413;  // as the browser's listener answers: unsigned, before the body is read
      response.headers["Content-Type"] = "application/json";
      response.body = "{\"error\":\"TOO_LARGE\",\"message\":\"body\"}";
    } else {
      response.status = 400;
    }
    std::string out = "HTTP/1.1 " + std::to_string(response.status) + " " + Reason(response.status) + "\r\nContent-Length: " + std::to_string(response.body.size()) + "\r\nConnection: close\r\n";
    for (const auto& kv : response.headers) out += kv.first + ": " + kv.second + "\r\n";
    out += "\r\n" + response.body;
    WriteAll(client, out);
    close(client);
  }
}

HttpResponse HttpCall(const std::string& host, int port, const HttpRequest& request, int timeout_seconds) {
  HttpResponse res;
  res.status = 0;  // no answer: connect, read or parse failed (the default of HttpResponse is 200, which is not what a failure means)
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return res;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1 || connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) { close(fd); return res; }
  std::string out = request.method + " " + request.target + " HTTP/1.1\r\nHost: " + host + "\r\nContent-Length: " + std::to_string(request.body.size()) + "\r\nConnection: close\r\n";
  for (const auto& kv : request.headers) out += kv.first + ": " + kv.second + "\r\n";
  out += "\r\n" + request.body;
  WriteAll(fd, out);
  // The answer may be no larger than its route allows (ResponseBodyLimit): a longer declared body is refused before it is read, and an undeclared
  // one stops at the limit, so a hostile answer can't make this read and keep more than that.
  std::string raw;
  const size_t limit = ResponseBodyLimit(request.target);
  bool too_large = false;
  const bool ok = ReadAll(fd, &raw, limit + 64 * 1024, timeout_seconds * 1000, &too_large, limit);
  close(fd);
  HttpResponse parsed;
  if (ok && Parse(raw, false, nullptr, &parsed)) return parsed;
  return res;
}

}  // namespace crescent::sync::tools
