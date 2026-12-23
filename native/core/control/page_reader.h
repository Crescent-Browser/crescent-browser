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
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/control/page_act.h"
#include "native/core/control/page_read.h"
#include "native/core/control/page_verbs.h"

namespace crescent::control {

struct CdpReply {
  bool ok = false;
  bool gone = false;       // the tab is gone, or nothing is attached to it
  bool moved = false;      // the page has another document, or is going to one: the message was not sent, or its answer is not the one this read asked for
  // When ok. A number with a fraction is rounded, as the core's JSON has none: so the value `Runtime.evaluate` gives is not here but in `resultJson`, the
  // JSON of it as text, whole.
  Json result;
  std::string error;       // the protocol's own message, when not
  bool too_large = false;  // the page's answer was over kMaxCdpMessage (a picture: kMaxCdpPicture) and was not read
};

// What an act has caused so far, as the browser sees it (CdpPort::Effects).
struct ActEffects {
  bool navigating = false;  // a navigation to another document is under way in the main frame
  bool dialog = false;      // a dialog or a chooser is open over the tab or its window
  bool new_tab = false;     // the page opened a tab or a window since BeginAct
  std::string download;     // the name of a download the page began since BeginAct; empty with none
  bool gone = false;        // the tab, or the page's client, went
};

// What the reader needs from the browser: one protocol message to one tab's page, and the time. A read is bound to the page as it is when it begins, and the
// port keeps it to that.
class CdpPort {
 public:
  CdpPort();
  virtual ~CdpPort();
  // One act on a tab at a time: two would mix their input. False while another read of this port holds the tab.
  bool TakeTab(const std::string& tab);
  void FreeTab(const std::string& tab);
  // Binds a read to the tab's page: its committed main-frame document, now. 0 when there is none to bind to: nothing is attached, or a navigation to another
  // document is under way in the main frame. The number is this read's, and is given back to Close.
  virtual uint64_t Open(const std::string& profile_dir, const std::string& live) = 0;
  // Sends `method` of PageCdpMethods() to the page the read was bound to, and only while that page is still the tab's committed document and no navigation to
  // another is under way; else nothing is sent and `done` gets `moved` (or `gone`). `done` runs once, later, and never during this call. A method that is not on the
  // list is not sent: `done` gets an error.
  virtual void Send(uint64_t read, const std::string& method, Json params, std::function<void(CdpReply)> done) = 0;
  // The read is over: what it still waits for is dropped at once, and nothing answers it later. Anything the read turned on in the page is turned off.
  virtual void Close(uint64_t read) = 0;
  // An act is about to begin on the page the read is bound to: the tab is kept drawing, so that input reaches one that is behind, until the read is closed (and a
  // little longer), and what it causes from now on is told by Effects.
  virtual void BeginAct(uint64_t /*read*/) {}
  virtual ActEffects Effects(uint64_t read);
  // Whether the frame that has the keyboard is the tab's main frame (or none has it). A key goes to the frame that has the keyboard, whatever was looked at, so
  // this is asked in the same task as the send.
  virtual bool FocusInMainFrame(uint64_t read);
  // Sends what lets go of a button or a key an act left down: as Send, but a navigation that has not committed does not stop it, and nobody hears the answer.
  // With another document committed, nothing is sent.
  virtual void LetGo(uint64_t read, const std::string& method, Json params);
  // Runs `task` once, after `ms` milliseconds.
  virtual void After(int64_t ms, std::function<void()> task) = 0;
  virtual int64_t NowMs() = 0;

 private:
  std::set<std::string> acting_;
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
  // An act ends here when the grant it runs under was taken back. Nothing else is affected.
  void CheckAllowed();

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

  // The verbs that act (page_act.cc).
  void StartAct();
  const std::string& Verb() const;  // the verb, or what `find` was told to do
  void ActFind();
  void ActElement(std::string object);
  void ActAt(const std::string& object);
  void ActSelect(const std::string& object);
  void ActPressAt(const std::string& object, int64_t x, int64_t y);
  void ActWrite(const std::string& object);
  void CheckKeyboard(const std::string& object, std::function<void()> then);
  void TypeNext(const std::string& object, size_t at);
  void ActPress();
  void ActScroll();
  void ActInWorld(const char* function, Json arguments, std::function<void(const Json&)> then);
  void CallAct(const std::string& object, const char* function, Json arguments, std::function<void(const Json&)> then);
  // What is under a point, as the browser's own hit test finds it, and whether it may be pressed (for `object`) or turned over (with none).
  void LookUnder(const std::string& object, const Json& at, std::function<void(const Json&)> then);
  // `point` again, at the same place, then LookUnder: run right before an event of the pointer.
  void LookAgain(const std::string& object, int64_t x, int64_t y, std::function<void(const Json&)> then);
  // Every message that changes the page goes through here. `last` says it is the one whose answer means the act was done.
  void SendInput(const std::string& method, Json params, bool last, std::function<void(const CdpReply&)> then);
  void Input(const std::string& method, Json params, bool last, std::function<void()> then);
  void Mouse(const char* type, int64_t x, int64_t y, int64_t click_count, bool last, std::function<void()> then);
  // A key: down with no text, then `then_type`, which puts in what it types (or nothing) and calls the step it is given, then up, when the keyboard is still
  // somewhere the key may be let go.
  void Stroke(const KeyStroke& stroke, bool last, std::function<void(std::function<void()>)> then_type, std::function<void()> then);
  void LetUp(std::function<void()> then);
  bool KeyboardHere();
  // Lets go of what is still down, at a place that makes no click. Run on every way out.
  void LetGoAll();
  bool StillAllowed() const;
  void Revoked();
  void Watch();
  void Settle();
  void SettleStep();
  // The answer of an act: `confirmed` is false when input was sent and it is not known that the act was done.
  void Report();

  void ReadElement();
  void ReadCount();
  void ReadSnapshot();
  void FinishSnapshot();
  void ReadTitleOrUrl();
  void ReadEval();
  void ReadScreenshot();
  void TakePicture(Json params, bool cut);
  // Whether the page may be pictured now, and its device scale; else the read ends saying why not.
  bool MayPicture(double* scale);
  // Holds the tab for this call alone (CdpPort::TakeTab), or ends it.
  bool HoldTab();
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
    std::function<void(uint64_t)> BeginAct;
    std::function<ActEffects(uint64_t)> Effects;
    std::function<bool(uint64_t)> FocusInMainFrame;
    std::function<void(uint64_t, const std::string&, Json)> LetGo;
    std::function<bool(const std::string&)> TakeTab;
    std::function<void(const std::string&)> FreeTab;
    std::function<void(int64_t, std::function<void()>)> After;
    std::function<int64_t()> NowMs;
    std::function<std::optional<PageTabFacts>(const std::string&, const std::string&)> PageTab;
  };
  Links cdp_;
  ReadJob job_;
  Done done_;
  bool finished_ = false;
  bool made_objects_ = false;
  bool sent_ = false;    // an act's input was sent: from here on the page's moving is what the act did
  bool landed_ = false;  // the input that does the act was answered
  bool evaluated_ = false;  // `eval` was answered: what it gave stands, wherever the tab goes
  bool final_ = false;   // that input was sent: a dialog that opens now is its answer
  std::string taken_;    // the tab this act holds (CdpPort::TakeTab)
  bool mouse_down_ = false;
  Json key_up_;  // what lets the held key go; null when none is down
  Json act_data_ = Json::MakeObject();  // what the reply of an act says
  std::vector<std::string> characters_;  // what `type` types, one by one
  int64_t settle_from_ms_ = 0;
  std::string group_;  // the protocol object group of this read's handles
  std::string main_frame_;  // the page's own frame, as the browser gave it when the read began
  uint64_t read_ = 0;       // the port's number for this read, once bound
  int64_t world_ = -1;      // the isolated world of the main frame, when made
  SnapshotRead snapshot_;
  int64_t started_ms_ = 0;
  int64_t deadline_ms_ = 0;  // when a `wait` gives up
};

}  // namespace crescent::control
