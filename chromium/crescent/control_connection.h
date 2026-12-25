// Copyright 2026 Crescent Authors. MIT License.
// One connection of the control channel (docs/plans/v0.2/cli-and-agents.md, sections 2.3 and 2.4): lines in, one at a time, the hello and its token first, a
// reply for each request. What a line gets is decided by native/core/control/server.h; what a request does, by the dispatcher on the UI thread. It lives on
// the listener's thread. POSIX only.
#ifndef CRESCENT_CONTROL_CONNECTION_H_
#define CRESCENT_CONTROL_CONNECTION_H_

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_descriptor_watcher_posix.h"
#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/synchronization/lock.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "native/core/control/server.h"

namespace crescent {

// How often Stop all has run. The UI thread counts; the listener's thread reads it when it takes a connection, and sends through it. Looking at the count and
// giving bytes to a socket are one step under the lock that counting takes: once Stop() has returned, a connection taken before it sends nothing more.
class ControlStops : public base::RefCountedThreadSafe<ControlStops> {
 public:
  struct Sent {
    ssize_t length = 0;  // what send() said
    int error = 0;       // errno, when `length` is negative
  };

  ControlStops();
  ControlStops(const ControlStops&) = delete;
  ControlStops& operator=(const ControlStops&) = delete;

  uint64_t count() const { return count_.load(); }
  // Counts a Stop all. A send that is under way ends first; it does not block, the sockets being non-blocking.
  void Stop();
  // send(2) for a connection taken at count `taken`. Nothing, and nothing is sent, when Stop all has run since.
  std::optional<Sent> Send(uint64_t taken, int fd, std::string_view bytes, int flags);
  // A test's: run between the look at the count and the send, on the thread that sends.
  void set_before_send_for_testing(base::RepeatingClosure hook);

 private:
  friend class base::RefCountedThreadSafe<ControlStops>;
  ~ControlStops();

  std::atomic<uint64_t> count_{0};
  base::Lock lock_;
  base::RepeatingClosure before_send_;  // under `lock_`
};

// One line of a connection that said hello, with what is known about who sent it.
struct ControlCall {
  ControlCall();
  ControlCall(const ControlCall&);
  ControlCall(ControlCall&&);
  ControlCall& operator=(ControlCall&&);
  ~ControlCall();

  control::RequestLine line;        // the request, or why the line is none
  std::string client;               // "crescent 0.2.0", as the hello said
  int64_t pid = 0;                  // the process at the other end; 0 where the system gives none
  std::string exe;                  // its program; empty when that cannot be told
  // What started it, as the system reports it: the app macOS holds responsible for it, else its parent process. The whole path of its file, or
  // control::StarterByName when the system gives none. Empty when nothing can be told.
  std::string starter;
  int64_t starter_pid = 0;
  std::optional<std::string> chat;  // as the hello gave it
  std::string connection;           // this connection's id: what an "Allow once" belongs to. Never logged.
  uint64_t stops = 0;               // how often Stop all had run when the connection was accepted
  // Says that the request is held, with the progress line to send now (none when it is empty). From then on the connection is also watched while the reply is
  // awaited: a client that ends its side has given up, and the connection closes. Held for the person's answer, and while a read of a page is under way. May be run
  // again, on the connection's thread or posted to it.
  base::RepeatingCallback<void(std::string)> hold;
};

// What a connection asks of the UI thread. Each is run on the connection's thread, and the first two answer, once, by running the callback they were given on
// that thread again.
struct ControlCallbacks {
  ControlCallbacks();
  ControlCallbacks(const ControlCallbacks&);
  ~ControlCallbacks();

  // The data of the reply to a hello, but for the connection's id.
  base::RepeatingCallback<void(base::OnceCallback<void(control::HelloData)>)> hello;
  // The reply's line for one request, or for a line that is none.
  base::RepeatingCallback<void(ControlCall, base::OnceCallback<void(std::string)>)> request;
  // A connection that said hello has closed: its "Allow once" grants and its prompts end. May be empty.
  base::RepeatingCallback<void(std::string connection)> closed;
};

// How long a connection is waited for before it is closed: for its hello, and while it takes none of a reply. A test gives shorter ones.
struct ControlWaits {
  base::TimeDelta hello = base::Milliseconds(control::kHelloTimeoutMs);
  base::TimeDelta reply_stall = base::Milliseconds(control::kReplyStallMs);
};

class ControlConnection {
 public:
  class Owner {
   public:
    virtual void TokenAccepted(int64_t pid) = 0;  // the hello had the right token
    virtual void WrongToken(int64_t pid) = 0;
    // A connection closed itself. It is taken away later, never during this call.
    virtual void Closed() = 0;

   protected:
    virtual ~Owner() = default;
  };

  ControlConnection(base::ScopedFD fd, std::string token, ControlCallbacks callbacks, ControlWaits waits, Owner* owner, scoped_refptr<ControlStops> stops);
  ControlConnection(const ControlConnection&) = delete;
  ControlConnection& operator=(const ControlConnection&) = delete;
  ~ControlConnection();

  void Start();
  void Close();
  bool closed() const { return !fd_.is_valid(); }
  bool said_hello() const { return said_hello_; }
  // ControlCall::connection, once it said hello.
  const std::string& id() const { return about_.connection; }
  // Stop all has run since the connection was taken: it gets nothing more, and is closed.
  bool stopped() const { return stops_->count() != about_.stops; }

 private:
  void Watch();
  void Readable();
  // Acts on the next whole line, when nothing else is under way.
  void Next();
  void Hello(const std::string& line);
  void HelloAnswered(control::HelloData data);
  void Answered(std::string line);
  // The request under way waits for the person: `event` goes out, and the other end is watched.
  void Held(std::string event);
  void Send(std::string line, bool then_close);
  void Flush();

  base::ScopedFD fd_;
  const std::string token_;
  const ControlCallbacks callbacks_;
  const ControlWaits waits_;
  const raw_ptr<Owner> owner_;
  const scoped_refptr<ControlStops> stops_;

  ControlCall about_;  // who this is, filled at the hello; `line` is set for each request
  control::LineBuffer in_;
  std::string out_;
  size_t written_ = 0;
  bool said_hello_ = false;
  bool busy_ = false;  // a line is being answered: nothing more is read until its reply has gone, unless it is held
  bool held_ = false;  // the request under way waits for the person
  bool replying_ = false;  // what is being sent ends with the reply
  size_t read_while_held_ = 0;
  bool end_of_input_ = false;
  bool close_after_reply_ = false;
  std::vector<char> chunk_;
  std::unique_ptr<base::FileDescriptorWatcher::Controller> read_watcher_;
  std::unique_ptr<base::FileDescriptorWatcher::Controller> write_watcher_;
  base::OneShotTimer hello_timer_;
  base::OneShotTimer stall_timer_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlConnection> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_CONNECTION_H_
