// Copyright 2026 Crescent Authors. MIT License.
// The reader that asks a page for what a read verb wants (docs/plans/v0.2/cli-and-agents.md, sections 4.5 and 4.6). It sends the fixed protocol methods of
// page_rules.h through a CdpPort, and the fixed functions of page_read.h in an isolated world, step by step, each answer starting the next. It holds no
// Chromium: the browser gives the port (chromium/crescent/control_browser.cc) and the tests give a fake one, answering from recorded replies.
//
// A reader is one call. It ends once, with a ReadOutcome, never during Start (the first step is taken from a task of the port's). After Cancel it says nothing
// more, and what the port still holds for it does nothing.
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "native/core/control/page_read.h"
#include "native/core/control/page_verbs.h"

namespace crescent::control {

struct CdpReply {
  bool ok = false;
  bool gone = false;       // the tab is gone, or nothing is attached to it
  bool moved = false;      // the page has another document, or is going to one: the message was not sent, or its answer is not the one this read asked for
  Json result;             // when ok
  std::string error;       // the protocol's own message, when not
  bool too_large = false;  // the page's answer was over kMaxCdpMessage and was not read
};

// What the reader needs from the browser: one protocol message to one tab's page, and the time. A read is bound to the page as it is when it begins, and the
// port keeps it to that.
class CdpPort {
 public:
  virtual ~CdpPort() = default;
  // Binds a read to the tab's page: its committed main-frame document, now. 0 when there is none to bind to: nothing is attached, or a navigation to another
  // document is under way in the main frame. The number is this read's, and is given back to Close.
  virtual uint64_t Open(const std::string& profile_dir, const std::string& live) = 0;
  // Sends `method` of PageCdpMethods() to the page the read was bound to, and only while that page is still the tab's committed document and no navigation to
  // another is under way; else nothing is sent and `done` gets `moved` (or `gone`). `done` runs once, later, and never during this call. A method that is not on the
  // list is not sent: `done` gets an error.
  virtual void Send(uint64_t read, const std::string& method, Json params, std::function<void(CdpReply)> done) = 0;
  // The read is over: what it still waits for is dropped at once, and nothing answers it later. Anything the read turned on in the page is turned off.
  virtual void Close(uint64_t read) = 0;
  // Runs `task` once, after `ms` milliseconds.
  virtual void After(int64_t ms, std::function<void()> task) = 0;
  virtual int64_t NowMs() = 0;
};

class PageReader : public std::enable_shared_from_this<PageReader> {
 public:
  using Done = std::function<void(ReadOutcome)>;
  // Starts the read and returns the reader, which the caller keeps until it is over or does not want its answer.
  static std::shared_ptr<PageReader> Start(CdpPort& cdp, PageHost& pages, ReadJob job, Done done);

  PageReader(CdpPort& cdp, PageHost& pages, ReadJob job, Done done);
  PageReader(const PageReader&) = delete;
  PageReader& operator=(const PageReader&) = delete;
  ~PageReader();

  // Nothing more is said, and nothing more is asked of the page.
  void Cancel();
  bool finished() const { return finished_; }

 private:
  void Begin();
  void Call(const std::string& method, Json params, std::function<void(CdpReply)> then);
  void Later(int64_t ms, std::function<void()> task);
  bool Broken(const CdpReply& reply);
  // The tab must still show the site that was allowed (and, but for a `wait`, the document the read began in): checked before every call to the page, before
  // every look at what the browser knows of the tab, and before the answer is given. Guard ends the read, with the error, when it does not hold.
  std::optional<Error> Changed(std::optional<PageTabFacts>* facts);
  bool Guard(std::optional<PageTabFacts>* facts);
  void Fail(Error error);
  void Succeed(Json data);
  void Finish(ReadOutcome outcome);
  void ReleaseObjects();
  // The error for a page that has another document than the one the read began in: unknown_ref when it was a ref that was read, else navigation_failed.
  Error MovedError() const;
  // Binds the read to the page (Open) and goes on, or ends it saying the page is going to another document.
  void Bind(std::function<void()> then);

  // The isolated world of the page's own frame, made once for the read.
  void World(std::function<void(int64_t)> then);
  // The element the job names, as an object of the page: nothing when a selector finds none.
  void Locate(std::function<void(std::optional<std::string>)> then);
  void CallOn(const std::string& object, const char* function, Json arguments, std::function<void(const Json&)> then);
  void CallInWorld(const char* function, Json arguments, std::function<void(const CdpReply&)> then);

  void ReadElement();
  void ReadCount();
  void ReadSnapshot();
  void FinishSnapshot();
  void ReadTitleOrUrl();
  void ReadWait();
  void Poll();
  void PollElement();
  void PollLoad();
  void TimedOut();
  void Waited(const char* what);

  // What the reader calls, held as functions that the constructor makes from the port and the host the caller owns: a member that is a reference or a raw
  // pointer is not allowed where the browser compiles this, and the caller keeps both for as long as the reader is not over (it Cancels it first).
  struct Links {
    std::function<uint64_t(const std::string&, const std::string&)> Open;
    std::function<void(uint64_t, const std::string&, Json, std::function<void(CdpReply)>)> Send;
    std::function<void(uint64_t)> Close;
    std::function<void(int64_t, std::function<void()>)> After;
    std::function<int64_t()> NowMs;
    std::function<std::optional<PageTabFacts>(const std::string&, const std::string&)> PageTab;
  };
  Links cdp_;
  ReadJob job_;
  Done done_;
  bool finished_ = false;
  bool made_objects_ = false;
  std::string group_;  // the protocol object group of this read's handles
  std::string main_frame_;  // the page's own frame, as the browser gave it when the read began
  uint64_t read_ = 0;       // the port's number for this read, once bound
  int64_t world_ = -1;      // the isolated world of the main frame, when made
  SnapshotRead snapshot_;
  int64_t started_ms_ = 0;
  int64_t deadline_ms_ = 0;  // when a `wait` gives up
};

}  // namespace crescent::control
