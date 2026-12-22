// Copyright 2026 Crescent Authors. MIT License.
// What a page of yours is sent: one dictionary, made from a page as read (crescent/pages_read.h) and what is known of each section. Pure. Every text in it is shown as
// text by page.js; nothing in it is markup. The one thing that is markup, an `html` section's file, is not in it: the dictionary names the frame that shows it.
//
//   { state: "ok" | "missing" | "private" | "error", name, title, columns, problem, notes: [text], sections: [ section ] }
//   section = { id, kind, title, state: "loading" | "ok" | "empty" | "error" | "waiting" | "off" | "later", message, note,
//               layout: "list" | "table" | "stat" | "text" | "frame", items | columns + rows | stats | text | frame, updated (seconds) }
#ifndef CRESCENT_PAGES_VIEW_H_
#define CRESCENT_PAGES_VIEW_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/function_ref.h"
#include "base/values.h"
#include "crescent/pages_read.h"

namespace crescent {

// What the service knows of one `script` or `mod` section now.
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
};

// The kinds that fetch are not built yet.
bool IsLaterSectionKind(config::SectionKind kind);

// `folder_error`: why pages/ as a whole could not be read now, so that an open page says it too.
base::DictValue PageView(const LoadedPage& page, const std::string& folder_error, base::FunctionRef<SectionState(const config::PageSection&)> state_of);
// A page that is not there (`name` is what was asked for, and is shown only when it is a page's name).
base::DictValue MissingPageView(std::string_view name, const std::string& why);
// What a Private or Guest window is told: nothing of the person's.
base::DictValue PrivatePageView();

}  // namespace crescent

#endif  // CRESCENT_PAGES_VIEW_H_
