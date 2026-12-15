// Copyright 2026 Crescent Authors. MIT License.
// The split views closing as one (crescent/split_close.cc), and what their
// pages still owe them: an answer to "Leave site?", or the report that a page
// told to close has run its unload handlers. A split view has one close under
// way at a time, and an answer or report owed to a close never closes a page on
// its own, whatever became of that close. Pure; tested in sidebar_policy_smoke
// (SPLIT_CLOSE_PASS).
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "base/time/time.h"

namespace crescent {

// How long pages that agreed to be left may take to report that they closed
// before the split view closes without their report. Content gives a page half
// a second, so only a lost report takes this long.
inline constexpr base::TimeDelta kSplitCloseDeadline = base::Seconds(5);
// How long after a page was told to close its reports are still taken for that.
// There can be two: content reports for a page whose handlers overrun the half
// second, and the page's own report follows.
inline constexpr base::TimeDelta kSplitCloseLateReport = base::Minutes(1);
// How long after a page showed another document than the one asked, the old
// one's answer is waited for before the page is asked again.
inline constexpr base::TimeDelta kSplitCloseOldAnswer = base::Seconds(2);

class SplitCloseLedger {
 public:
  using Page = uintptr_t;  // One per web page for as long as it exists; 0 is none.
  using Id = uint64_t;     // One per close, never used again; 0 is none.

  SplitCloseLedger();
  ~SplitCloseLedger();

  // The close of `split` under way, 0 for none.
  Id Under(const std::string& split) const {
    for (const auto& [id, close] : open_)
      if (close.split == split) return id;
    return 0;
  }
  // A close of `split` begins: `ask` are the pages to ask before they are left,
  // in order. 0, changing nothing, while another close of it is under way.
  Id Begin(const std::string& split, std::vector<Page> ask) {
    if (Under(split)) return 0;
    Close& close = open_[++last_];
    close.split = split;
    close.ask = std::move(ask);
    return last_;
  }
  bool IsOpen(Id id) const { return open_.contains(id); }
  // `page` joined the split view since the close began: it is asked too.
  void Add(Id id, Page page) {
    if (Close* close = Open(id)) close->ask.push_back(page);
  }
  // The page Next would give, 0 when none is left.
  Page Peek(Id id) const {
    const auto it = open_.find(id);
    return it == open_.end() || it->second.ask.empty() ? 0 : it->second.ask.front();
  }
  // The next page to ask whether it may be left, 0 when none is left.
  Page Next(Id id) {
    Close* close = Open(id);
    if (!close || close->ask.empty()) return 0;
    const Page page = close->ask.front();
    close->ask.erase(close->ask.begin());
    return page;
  }
  // `page` is being asked, and owes the close an answer.
  void Asking(Id id, Page page) {
    Close* close = Open(id);
    if (!close) return;
    close->asked = page;
    Owed& owed = owed_[page];
    owed.asker = id;
    owed.replaced = base::TimeTicks();
  }
  // It needed no question after all.
  void Unasked(Id id, Page page) {
    if (Close* close = Open(id); close && close->asked == page) close->asked = 0;
    if (auto it = owed_.find(page); it != owed_.end() && it->second.asker == id) {
      it->second.asker = 0;
      Drop(it);
    }
  }
  // The page the close waits for an answer from, 0 for none.
  Page Asked(Id id) const {
    const auto it = open_.find(id);
    return it == open_.end() ? 0 : it->second.asked;
  }

  // `page`'s answer. `owed`: a split view close asked the question, so the
  // answer is its business. `close`: that close, while it still waits for this
  // answer; 0 when it is over, and then a "leave" must not close the page.
  struct Answer {
    bool owed = false;
    Id close = 0;
  };
  Answer Answered(Page page, bool proceed) {
    const auto it = owed_.find(page);
    if (it == owed_.end() || !it->second.asker) return {};
    const Id id = it->second.asker;
    it->second.asker = 0;
    Drop(it);
    Close* close = Open(id);
    if (!close || close->asked != page) return {.owed = true};
    close->asked = 0;
    if (proceed) close->agreed.push_back(page);
    return {.owed = true, .close = id};
  }
  // The pages that have agreed to be left, in order.
  std::vector<Page> Agreed(Id id) const {
    const auto it = open_.find(id);
    return it == open_.end() ? std::vector<Page>() : it->second.agreed;
  }

  // Every page agreed: `told` are told to close now (those with unload
  // handlers to run), and the close waits for each one's report.
  void Tell(Id id, const std::vector<Page>& told, base::TimeTicks now) {
    Close* close = Open(id);
    if (!close) return;
    for (const Page page : told) {
      Owed& owed = owed_[page];
      owed.teller = id;
      owed.told = now;
      close->waiting.push_back(page);
    }
  }
  // Whether the close still waits for a page it told to close.
  bool Waiting(Id id) const {
    const auto it = open_.find(id);
    return it != open_.end() && !it->second.waiting.empty();
  }
  // `page` reports that it closed. `held`: a split view close told it to, so the
  // page stays (its split view closes it, or nothing does), however often it
  // reports. `done`: the close that now waits for no page.
  struct Report {
    bool held = false;
    Id done = 0;
  };
  Report Closed(Page page, base::TimeTicks now) {
    const auto it = owed_.find(page);
    if (it == owed_.end() || !it->second.teller) return {};
    if (now - it->second.told > kSplitCloseLateReport) {
      // Too late to be that report: the page's close is somebody else's.
      it->second.teller = 0;
      Drop(it);
      return {};
    }
    return {.held = true, .done = StopWaiting(it->second.teller, page)};
  }
  // Forgets reports too late to count, and answers a document the page no longer
  // shows will not give any more.
  void Expire(base::TimeTicks now) {
    std::erase_if(owed_, [now](auto& entry) {
      Owed& owed = entry.second;
      if (owed.teller && now - owed.told > kSplitCloseLateReport) owed.teller = 0;
      if (owed.asker && !owed.replaced.is_null() && now - owed.replaced > kSplitCloseLateReport) owed.asker = 0;
      return !owed.asker && !owed.teller;
    });
  }

  // The close is over: finished, or called off. What its pages still owe it
  // stays owed.
  void End(Id id) { open_.erase(id); }
  // `page` closes on its own now: nothing it owed a split view close counts.
  // Returns the close that was waiting for its answer, which will not reach it:
  // that close is to be called off.
  Id Forget(Page page) {
    const auto it = owed_.find(page);
    if (it == owed_.end()) return 0;
    const Id asker = it->second.asker;
    owed_.erase(it);
    return asker && Asked(asker) == page ? asker : 0;
  }
  // `page` shows another document. Returns the close that was waiting for the
  // old one's answer, to be called off. The answer stays owed: the old document
  // can still give it, and a late "leave" must not close the new one. (A page
  // told to close may still report.)
  Id Replaced(Page page, base::TimeTicks now) {
    const auto it = owed_.find(page);
    if (it == owed_.end() || !it->second.asker) return 0;
    it->second.replaced = now;
    return Asked(it->second.asker) == page ? it->second.asker : 0;
  }
  // Whether an old document's answer may be about to come: asked again now,
  // `page` could not tell the two answers apart.
  bool OldAnswerDue(Page page, base::TimeTicks now) const {
    const auto it = owed_.find(page);
    return it != owed_.end() && it->second.asker && !it->second.replaced.is_null() &&
           now - it->second.replaced < kSplitCloseOldAnswer;
  }
  // The page is gone, and nothing more comes from it. `lost`: the close that
  // was waiting for its answer. `done`: the close that now waits for no page.
  struct Gone {
    Id lost = 0;
    Id done = 0;
  };
  Gone Destroyed(Page page) {
    Gone gone;
    const auto it = owed_.find(page);
    if (it == owed_.end()) return gone;
    if (it->second.asker && Asked(it->second.asker) == page) gone.lost = it->second.asker;
    if (it->second.teller) gone.done = StopWaiting(it->second.teller, page);
    owed_.erase(it);
    return gone;
  }
  // Whether anything is still owed by `page`.
  bool Tracks(Page page) const { return owed_.contains(page); }

 private:
  struct Close {
    std::string split;
    std::vector<Page> ask;
    Page asked = 0;
    std::vector<Page> agreed;
    std::vector<Page> waiting;
  };
  struct Owed {
    Id asker = 0;   // The close an answer is owed to, 0 for none.
    Id teller = 0;  // The close that last told it to close, 0 for none.
    base::TimeTicks told;
    // When the page showed another document than the one asked; null otherwise.
    base::TimeTicks replaced;
  };
  Close* Open(Id id) {
    const auto it = open_.find(id);
    return it == open_.end() ? nullptr : &it->second;
  }
  // `id` stops waiting for `page`; returns `id` when it waited for it and now
  // waits for none.
  Id StopWaiting(Id id, Page page) {
    Close* close = Open(id);
    if (!close || !std::erase(close->waiting, page)) return 0;
    return close->waiting.empty() ? id : 0;
  }
  void Drop(std::map<Page, Owed>::iterator it) {
    if (!it->second.asker && !it->second.teller) owed_.erase(it);
  }

  std::map<Id, Close> open_;
  std::map<Page, Owed> owed_;
  Id last_ = 0;
};

inline SplitCloseLedger::SplitCloseLedger() = default;
inline SplitCloseLedger::~SplitCloseLedger() = default;

}  // namespace crescent
