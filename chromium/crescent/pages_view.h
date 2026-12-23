// Copyright 2026 Crescent Authors. MIT License.
// What a page of yours is sent: one dictionary, made from a page as read (crescent/pages_read.h) and what is known of each section. Pure. Every text in it is shown as
// text by page.js; nothing in it is markup. The one thing that is markup, an `html` section's file, is not in it: the dictionary names the frame that shows it.
//
//   { state: "ok" | "missing" | "private" | "error", name, title, columns, problem, notes: [text], sections: [ section ] }
//   section = { id, kind, title, state: "loading" | "ok" | "empty" | "error" | "waiting" | "off" | "later", message, note,
//               layout: "list" | "table" | "stat" | "text" | "frame", items | columns + rows | stats | text | frame, updated (seconds) }
// An item of a fetched list may carry when, end (seconds) or day, lastDay ("2026-12-22"). The service adds consent: { hosts: [text], allowed } for a page that fetches.
#ifndef CRESCENT_PAGES_VIEW_H_
#define CRESCENT_PAGES_VIEW_H_

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/values.h"
#include "crescent/pages_read.h"

namespace crescent {

// One line of what a `feed` or `calendar` section loaded. Every text is plain text and `url` is http, https or empty.
struct FetchedItem {
  FetchedItem();
  FetchedItem(const FetchedItem&);
  FetchedItem& operator=(const FetchedItem&);
  FetchedItem(FetchedItem&&);
  FetchedItem& operator=(FetchedItem&&);
  ~FetchedItem();
  std::string title;
  std::string url;
  std::string detail;            // an event's place
  std::optional<int64_t> when;   // an instant: published, or the event's start
  std::optional<int64_t> end;    // the event's end
  std::string day;               // an all-day event's first day, "2026-12-22"
  std::string last_day;          // and its last, when it has more than one
};

struct FetchedList {
  FetchedList();
  FetchedList(const FetchedList&);
  FetchedList& operator=(const FetchedList&);
  FetchedList(FetchedList&&);
  FetchedList& operator=(FetchedList&&);
  ~FetchedList();
  std::vector<FetchedItem> items;
  std::string note;     // what was left out
  int64_t loaded = 0;   // when, in seconds since 1970
};

// What was read from a `feed` or `calendar` answer: a list, or why not, or the feed a web page named.
struct ParsedSection {
  ParsedSection();
  ParsedSection(const ParsedSection&);
  ParsedSection& operator=(const ParsedSection&);
  ParsedSection(ParsedSection&&);
  ParsedSection& operator=(ParsedSection&&);
  ~ParsedSection();
  std::optional<FetchedList> list;
  std::string error;
  std::string discovered;
};

// What a person allows for a section that fetches: its host, or "secret:NAME" for a calendar whose address is a secret (the host is in the secret, and is not told). Empty
// for a section that fetches nothing.
std::string FetchSource(const config::PageSection& section);
// The sources a page fetches from: those of its `feed`, `unwatched` and `calendar` sections.
std::set<std::string> FetchHosts(const config::PageFile& file);

// What the service knows of one section that runs, is sent or is fetched.
struct SectionState {
  SectionState();
  SectionState(const SectionState&);
  SectionState& operator=(const SectionState&);
  SectionState(SectionState&&);
  SectionState& operator=(SectionState&&);
  ~SectionState();
  std::optional<config::SectionData> data;  // the last that read cleanly
  std::string error;                        // why the last run gave none
  std::string waiting;                      // why a script may not run now, in a sentence: it waits for the person
  bool mod_on = false;                      // the section's mod is installed and on
  std::optional<FetchedList> fetched;       // the last load that read cleanly
  bool allowed = false;                     // the person allowed the section's host
  // `unwatched` only. The entries of the loaded feed that are not in the history, at most `show`: all a page is ever given of it. None until it was compared.
  bool history_allowed = false;  // the person let the page read the history of its hosts
  std::optional<std::vector<FetchedItem>> unopened;
  size_t elsewhere = 0;          // of those, on a host whose history is not read
};

// The mod a section is filled by: a `mod` section's, or the source of `quotes`; empty for any other.
std::string ModOf(const config::PageSection& section);
// The script a section runs: a `script` section's, or the source of `quotes`; empty for any other.
std::string ScriptOf(const config::PageSection& section);

// `folder_error`: why pages/ as a whole could not be read now, so that an open page says it too.
base::DictValue PageView(const LoadedPage& page, const std::string& folder_error, base::FunctionRef<SectionState(const config::PageSection&)> state_of);
// A page that is not there (`name` is what was asked for, and is shown only when it is a page's name).
base::DictValue MissingPageView(std::string_view name, const std::string& why);
// What a Private or Guest window is told: nothing of the person's.
base::DictValue PrivatePageView();

}  // namespace crescent

#endif  // CRESCENT_PAGES_VIEW_H_
