// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/cli/control_client.h"

#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <chrono>

#include "native/core/fs/fs.h"

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <libproc.h>
#endif

namespace crescent::cli {

namespace {

namespace fs = crescent::fs;
using control::ErrorCode;
using Clock = std::chrono::steady_clock;

#if defined(MSG_NOSIGNAL)
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;  // macOS: the socket has SO_NOSIGPIPE (control::ConnectUnix)
#endif

int Remaining(Clock::time_point deadline) {
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
  return left > 0 ? static_cast<int>(left) : 0;
}

// Waits for `events`; false at the deadline.
bool Wait(int fd, short events, Clock::time_point deadline) {
  while (true) {
    pollfd poll_for{fd, events, 0};
    const int ready = poll(&poll_for, 1, Remaining(deadline));
    if (ready > 0) return true;
    if (ready == 0 || errno != EINTR) return false;
  }
}

// The whole text, or as much of it as the other side takes before it goes away or the deadline passes. A failure shows up as the next read's end.
void Send(int fd, const std::string& text, Clock::time_point deadline) {
  size_t sent = 0;
  while (sent < text.size()) {
    const ssize_t wrote = send(fd, text.data() + sent, text.size() - sent, kSendFlags);
    if (wrote > 0) {
      sent += static_cast<size_t>(wrote);
      continue;
    }
    if (wrote < 0 && errno == EINTR) continue;
    if (wrote < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && Wait(fd, POLLOUT, deadline)) continue;
    return;
  }
}

enum class Read { kLine, kClosed, kTimeout, kTooLong };

class Lines {
 public:
  explicit Lines(int fd) : fd_(fd) {}

  Read Next(Clock::time_point deadline, std::string* line) {
    while (true) {
      const size_t end = buffer_.find('\n', searched_);
      if (end != std::string::npos) {
        if (end > control::kMaxReplyLine) return Read::kTooLong;
        line->assign(buffer_, 0, end);
        buffer_.erase(0, end + 1);
        searched_ = 0;
        return Read::kLine;
      }
      searched_ = buffer_.size();
      if (buffer_.size() > control::kMaxReplyLine) return Read::kTooLong;
      if (!Wait(fd_, POLLIN, deadline)) return Read::kTimeout;
      std::array<char, 65536> chunk;
      const ssize_t got = recv(fd_, chunk.data(), chunk.size(), 0);
      if (got > 0) {
        buffer_.append(chunk.data(), static_cast<size_t>(got));
        continue;
      }
      if (got < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
      return Read::kClosed;
    }
  }

 private:
  const int fd_;
  std::string buffer_;
  size_t searched_ = 0;
};

class Socket {
 public:
  explicit Socket(int fd) : fd_(fd) {}
  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;
  ~Socket() {
    if (fd_ >= 0) close(fd_);
  }
  int fd() const { return fd_; }

 private:
  const int fd_;
};

// The program a process runs, or empty.
std::string ProcessExecutable(long pid) {
#if defined(__APPLE__)
  std::array<char, PROC_PIDPATHINFO_MAXSIZE> path{};
  const int length = proc_pidpath(static_cast<int>(pid), path.data(), static_cast<uint32_t>(path.size()));
  return length > 0 ? std::string(path.data(), static_cast<size_t>(length)) : std::string();
#else
  return fs::Canonical("/proc/" + std::to_string(pid) + "/exe");
#endif
}

control::Error VersionMismatch(const control::Endpoint& endpoint, control::VersionRange browser) {
  const std::string tool = ToolBesideExecutable(ProcessExecutable(endpoint.pid));
  return control::MakeError(ErrorCode::kVersionMismatch,
                            "This crescent speaks protocol " + std::to_string(control::kClientVersions.min) + " to " + std::to_string(control::kClientVersions.max) +
                                " and the running Crescent speaks " + std::to_string(browser.min) + " to " + std::to_string(browser.max) + ": use " +
                                (tool.empty() ? std::string("the crescent inside the app that is running") : fs::ShownName(tool)) + ".");
}

}  // namespace

std::string ProductDirName(const std::string& info_plist) {
  std::string name;
#if defined(__APPLE__)
  const CFDataRef data = CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(info_plist.data()), static_cast<CFIndex>(info_plist.size()));
  if (!data) return name;
  const CFPropertyListRef plist = CFPropertyListCreateWithData(kCFAllocatorDefault, data, kCFPropertyListImmutable, nullptr, nullptr);
  CFRelease(data);
  if (!plist) return name;
  if (CFGetTypeID(plist) == CFDictionaryGetTypeID()) {
    const void* value = CFDictionaryGetValue(static_cast<CFDictionaryRef>(plist), CFSTR("CrProductDirName"));
    if (value && CFGetTypeID(value) == CFStringGetTypeID()) {
      std::array<char, 1024> text{};
      if (CFStringGetCString(static_cast<CFStringRef>(value), text.data(), static_cast<CFIndex>(text.size()), kCFStringEncodingUTF8)) name = text.data();
    }
  }
  CFRelease(plist);
#else
  static_cast<void>(info_plist);
#endif
  return name;
}

std::string BundleProductDir(const Environment& env) {
  if (env.os != config::Os::kMac || env.executable.empty()) return std::string();
  const std::string real = fs::Canonical(env.executable);
  const size_t cut = real.rfind("/Contents/MacOS/");
  if (cut == std::string::npos || real.find('/', cut + 16) != std::string::npos) return std::string();
  std::string plist;
  if (fs::ReadRegularFile(real.substr(0, cut) + "/Contents/Info.plist", size_t{1} << 20, &plist) != fs::ReadOutcome::kOk) return std::string();
  return ProductDirName(plist);
}

std::string ToolBesideExecutable(const std::string& executable) {
  // The browser's own executable is <app>/Contents/MacOS/<name>; a helper's app is nested inside, so the first app is the outer one.
  const size_t cut = executable.find(".app/Contents/");
  return cut == std::string::npos ? std::string() : executable.substr(0, cut) + ".app/Contents/MacOS/crescent";
}

std::string RunDirFor(const Environment& env) {
  control::RunDirInputs inputs;
  inputs.mac = env.os == config::Os::kMac;
  inputs.darwin_temp_dir = env.darwin_temp_dir;
  inputs.xdg_runtime_dir = env.Var("XDG_RUNTIME_DIR").value_or(std::string());
  inputs.uid = static_cast<unsigned long>(geteuid());
  return control::RunDirPath(inputs);
}

Browser FindBrowser(const std::optional<std::string>& user_data_dir, const Environment& env) {
  control::TargetInputs inputs;
  inputs.option_user_data_dir = user_data_dir;
  inputs.env_user_data_dir = env.Var("CRESCENT_USER_DATA_DIR");
  inputs.env_endpoint = env.Var("CRESCENT_CONTROL_ENDPOINT");
  inputs.home = env.Var("HOME").value_or(std::string());
  inputs.bundle_product_dir = BundleProductDir(env);
  const control::Target target = control::ChooseTarget(inputs);

  Browser browser;
  browser.user_data_dir = target.user_data_dir;
  if (!target.error.empty()) {
    browser.error = control::MakeError(ErrorCode::kBadArgs, target.error);
    return browser;
  }
  if (target.source == control::TargetSource::kNone) {
    browser.error = control::MakeError(ErrorCode::kNotRunning,
                                       "This crescent is not inside the Crescent app, so it has no data folder of its own: give --user-data-dir <folder> or set CRESCENT_USER_DATA_DIR.");
    return browser;
  }
  const control::EndpointResult result = control::ReadEndpoint(target.endpoint_path, static_cast<unsigned long>(geteuid()));
  switch (result.outcome) {
    case control::EndpointOutcome::kFound:
      browser.endpoint = result.endpoint;
      break;
    case control::EndpointOutcome::kNotRunning:
      browser.error = control::MakeError(
          ErrorCode::kNotRunning, "Crescent is not running for " +
                                      fs::ShownName(target.user_data_dir.empty() ? target.endpoint_path : target.user_data_dir) +
                                      ": open it, or name another data folder with --user-data-dir.");
      break;
    case control::EndpointOutcome::kRefused:
      browser.error = control::MakeError(ErrorCode::kConnectFailed, result.why);
      break;
  }
  return browser;
}

CallResult CallBrowser(const control::Endpoint& endpoint, control::Request request, const ControlTimeouts& timeouts,
                       const std::function<void(const control::Event&)>& on_event) {
  CallResult result;
  const auto fail = [&result](ErrorCode code, std::string message) {
    result.error = control::MakeError(code, std::move(message));
    return result;
  };

  // The endpoint says what the browser speaks, so nothing is sent that it could not read.
  const std::optional<int> version = control::NegotiateVersion(control::kClientVersions, endpoint.protocol);
  if (endpoint.v != 1 || !version) {
    result.error = VersionMismatch(endpoint, endpoint.protocol);
    return result;
  }

  int why = 0;
  const Socket socket(control::ConnectUnix(endpoint.socket, &why));
  if (socket.fd() < 0) {
    if (why == ENOENT || why == ECONNREFUSED) return fail(ErrorCode::kNotRunning, "Crescent is no longer listening: open it again.");
    return fail(ErrorCode::kConnectFailed, "Crescent's socket could not be connected to (" + fs::ErrnoText(why) + ").");
  }
  Lines lines(socket.fd());
  std::string line;

  // Reads up to the next reply, handing on any progress line before it. Sets result.error and returns nullopt when there is none.
  const auto next_reply = [&](Clock::time_point deadline, bool hello) -> std::optional<control::Reply> {
    while (true) {
      switch (lines.Next(deadline, &line)) {
        case Read::kLine:
          break;
        case Read::kClosed:
          if (hello) {
            fail(ErrorCode::kBadToken, "Crescent closed the connection at the hello, as it does for a token it does not accept: it may have restarted, so try again.");
          } else {
            fail(ErrorCode::kConnectFailed, "Crescent closed the connection before it answered: see whether it is still running and try again.");
          }
          return std::nullopt;
        case Read::kTimeout:
          if (hello) {
            fail(ErrorCode::kConnectFailed, "Crescent did not answer the hello: see whether it is still responding and try again.");
          } else {
            fail(ErrorCode::kTimeout, "Crescent did not answer in time: try again.");
          }
          return std::nullopt;
        case Read::kTooLong:
          fail(ErrorCode::kTooLarge, "Crescent's reply is over 32 MiB: ask for less.");
          return std::nullopt;
      }
      control::Parsed<control::ServerLine> parsed = control::ParseServerLine(line, {*version, *version});
      if (!parsed) {
        if (parsed.code == ErrorCode::kVersionMismatch) {
          result.error = VersionMismatch(endpoint, endpoint.protocol);
        } else {
          fail(ErrorCode::kInternal, "Crescent's reply could not be read (" + parsed.why + ").");
        }
        return std::nullopt;
      }
      if (parsed.value->is_event) {
        if (on_event) on_event(parsed.value->event);
        continue;
      }
      return std::move(parsed.value->reply);
    }
  };

  control::Hello hello;
  hello.v = *version;
  hello.token = endpoint.token;
  hello.client_name = "crescent";
  hello.client_version = kClientVersion;
  std::string out;
  ErrorCode refused = ErrorCode::kBadRequest;
  if (!control::Serialize(hello, &out, &refused)) return fail(refused, "The hello could not be written.");
  Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(timeouts.hello_ms);
  Send(socket.fd(), out + "\n", deadline);
  std::optional<control::Reply> reply = next_reply(deadline, /*hello=*/true);
  if (!reply) return result;
  if (!reply->ok) {
    result.error = reply->error;
    return result;
  }
  control::Parsed<control::HelloData> data = control::ParseHelloData(reply->data);
  if (!data) return fail(ErrorCode::kInternal, "Crescent's answer to the hello could not be read (" + data.why + ").");
  result.hello = std::move(*data.value);
  if (!control::NegotiateVersion({*version, *version}, result.hello.protocol)) {
    result.error = VersionMismatch(endpoint, result.hello.protocol);
    return result;
  }

  request.v = *version;
  if (!control::Serialize(request, &out, &refused)) {
    return fail(refused, refused == ErrorCode::kTooLarge ? "The request is over 1 MiB: send less." : "The request holds text that is not UTF-8.");
  }
  deadline = Clock::now() + std::chrono::milliseconds(timeouts.reply_ms);
  Send(socket.fd(), out + "\n", deadline);
  reply = next_reply(deadline, /*hello=*/false);
  if (!reply) return result;
  if (!reply->ok) {
    result.error = reply->error;
    return result;
  }
  if (reply->id != request.id) return fail(ErrorCode::kInternal, "Crescent answered another request than the one sent.");
  result.data = std::move(reply->data);
  return result;
}

}  // namespace crescent::cli
