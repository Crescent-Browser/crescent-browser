// Copyright 2026 Crescent Authors. MIT License.
// The social sign-in listener on 127.0.0.1, against local connections that are not the browser coming back: idle, unfinished and refused ones.

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_executor.h"
#include "base/timer/timer.h"
#include "crescent/cloud_social_auth_server.h"
#include "net/base/address_list.h"
#include "net/base/io_buffer.h"
#include "net/base/network_handle.h"
#include "net/socket/tcp_client_socket.h"

namespace {

using crescent::cloud::NativeAuthorizationCallback;
using crescent::cloud::social_server::kMaxConnections;
using crescent::cloud::social_server::LoopbackServer;

constexpr char kState[] = "state_0123456789abcdef";
constexpr char kCode[] = "code_0123456789abcdef";

// One asynchronous socket step, waited for. A step that never ends fails the test.
class Step {
 public:
  net::CompletionOnceCallback callback() {
    return base::BindOnce(&Step::Done, base::Unretained(this));
  }
  int Wait(int result) {
    if (result != net::ERR_IO_PENDING) {
      return result;
    }
    base::OneShotTimer limit;
    limit.Start(FROM_HERE, base::Seconds(20), loop_.QuitClosure());
    loop_.Run();
    CHECK(done_) << "the listener left a connection open";
    return result_;
  }

 private:
  void Done(int result) {
    done_ = true;
    result_ = result;
    loop_.Quit();
  }
  base::RunLoop loop_;
  bool done_ = false;
  int result_ = 0;
};

class Client {
 public:
  explicit Client(int port)
      : socket_(net::AddressList(net::IPEndPoint(net::IPAddress::IPv4Localhost(), port)), nullptr, nullptr, nullptr, net::NetLogSource(), net::handles::kInvalidNetworkHandle) {
    Step step;
    CHECK_EQ(step.Wait(socket_.Connect(step.callback())), net::OK);
  }

  void Send(const std::string& data) {
    auto buffer = base::MakeRefCounted<net::DrainableIOBuffer>(base::MakeRefCounted<net::StringIOBuffer>(data), data.size());
    while (buffer->BytesRemaining() > 0) {
      Step step;
      const int sent = step.Wait(socket_.Write(buffer.get(), buffer->BytesRemaining(), step.callback(), crescent::cloud::social_server::kLoopbackAnnotation));
      CHECK_GT(sent, 0);
      buffer->DidConsume(sent);
    }
  }

  // Everything answered until the listener closes the connection.
  std::string ReadToClose() {
    std::string all;
    auto buffer = base::MakeRefCounted<net::IOBufferWithSize>(4096);
    while (true) {
      Step step;
      const int read = step.Wait(socket_.Read(buffer.get(), buffer->size(), step.callback()));
      if (read <= 0) {
        return all;
      }
      all.append(buffer->data(), read);
    }
  }

  // The start of the answer, from a connection the listener may keep open.
  std::string ReadSome() {
    auto buffer = base::MakeRefCounted<net::IOBufferWithSize>(4096);
    Step step;
    const int read = step.Wait(socket_.Read(buffer.get(), buffer->size(), step.callback()));
    return read > 0 ? std::string(buffer->data(), read) : std::string();
  }

 private:
  net::TCPClientSocket socket_;
};

std::string Request(int port, const std::string& state) {
  return "GET " + std::string(crescent::cloud::kNativeCallbackPrefix) + "code=" + kCode + "&state=" + state +
         " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n\r\n";
}

struct Listener {
  explicit Listener(base::TimeDelta deadline)
      : server(kState, base::BindOnce([](std::string* code, NativeAuthorizationCallback callback) { *code = callback.code; }, &code), deadline),
        port(server.Listen()) {
    CHECK_GT(port, 0);
  }
  std::string code;
  LoopbackServer server;
  const int port;
};

// Idle and unfinished connections are closed, and a refused request is closed after its answer.
void NothingHoldsAConnection() {
  Listener listener(base::Milliseconds(500));
  Client idle(listener.port);
  CHECK(idle.ReadToClose().empty());

  Client half(listener.port);
  half.Send("GET /oauth/callback HTTP/1.1\r\nHost: ");
  CHECK(half.ReadToClose().empty());

  // Whole headers, and a body that never comes.
  Client bodyless(listener.port);
  bodyless.Send("POST / HTTP/1.1\r\nContent-Length: 10\r\n\r\n");
  CHECK(bodyless.ReadToClose().empty());

  Client refused(listener.port);
  refused.Send(Request(listener.port, "state_of_another_attempt"));
  CHECK(refused.ReadToClose().starts_with("HTTP/1.1 404"));
  CHECK(listener.code.empty());

  Client browser(listener.port);
  browser.Send(Request(listener.port, kState));
  CHECK(browser.ReadSome().starts_with("HTTP/1.1 200"));
  CHECK_EQ(listener.code, kCode);
}

// With every place taken by idle connections, the browser still gets through at once.
void TheBrowserGetsThroughAFullListener() {
  // Longer than the test waits for anything, so only making room can let the browser in.
  Listener listener(base::Minutes(5));
  std::vector<std::unique_ptr<Client>> idle;
  for (int i = 0; i < kMaxConnections; ++i) {
    idle.push_back(std::make_unique<Client>(listener.port));
  }
  Client browser(listener.port);
  browser.Send(Request(listener.port, kState));
  CHECK(browser.ReadSome().starts_with("HTTP/1.1 200"));
  CHECK_EQ(listener.code, kCode);
  CHECK(idle.front()->ReadToClose().empty());
}

}  // namespace

int main() {
  base::AtExitManager at_exit;
  base::SingleThreadTaskExecutor executor(base::MessagePumpType::IO);
  NothingHoldsAConnection();
  TheBrowserGetsThroughAFullListener();
  return 0;
}
