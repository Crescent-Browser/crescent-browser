// Copyright 2026 Crescent Authors. MIT License.
// What a person reads when they archive a tab that is open on another computer (crescent/archive_elsewhere.h). Pure text, checked by other_computers_smoke.
#ifndef CRESCENT_ARCHIVE_ELSEWHERE_TEXT_H_
#define CRESCENT_ARCHIVE_ELSEWHERE_TEXT_H_

#include <cstddef>
#include <string>
#include <string_view>

namespace crescent::archive_elsewhere {

// The most of a page's title a question or a notice shows, in bytes (cut at a character).
inline constexpr size_t kMaxTitleShown = 80;

inline std::string ShortTitle(std::string_view title) {
  if (title.size() <= kMaxTitleShown) return std::string(title);
  size_t cut = kMaxTitleShown;
  while (cut > 0 && (static_cast<unsigned char>(title[cut]) & 0xC0) == 0x80) --cut;
  while (cut > 0 && title[cut - 1] == ' ') --cut;
  return std::string(title.substr(0, cut)) + "…";
}
inline std::string Quoted(std::string_view title) { return "“" + ShortTitle(title) + "”"; }

// The question.
inline std::string AskTitle(std::string_view title, std::string_view name) { return "Archive " + Quoted(title) + " on " + std::string(name) + "?"; }
inline std::string AskBody(std::string_view name) { return "It is open on " + std::string(name) + ". Archiving it closes the page there too."; }

// The "×", its tooltip and its name for a screen reader; the row that waits, and its Undo.
inline std::string CrossText(std::string_view name) { return "Archive on " + std::string(name); }
inline std::string WaitingText(std::string_view name) { return "Will be archived when " + std::string(name) + " is online"; }
inline std::string UndoText(std::string_view title) { return "Undo archiving " + Quoted(title); }
inline std::string NotSentText(std::string_view title) { return Quoted(title) + " was not archived. Try again in a moment."; }

// Whether the page is still an open tab there, so that its row stays and says why.
inline bool StaysOpen(std::string_view answer) { return answer != "done" && answer != "refused:gone" && answer != "refused:pinned"; }

// The answer in words. `what`: the page, quoted, or "it" ("It" for a page that is closed) on the page's own row.
inline std::string AnswerText(std::string_view answer, const std::string& what, const std::string& name) {
  const std::string kept = name + " kept " + what + " open. ";
  if (answer == "done") return what + " was archived on " + name + ".";
  if (answer == "refused:gone") return what + " was closed on " + name + " already.";
  if (answer == "refused:moved") return kept + "That tab shows another page now.";
  if (answer == "refused:pinned") return name + " kept " + (what == "It" ? "it" : what) + " open. It is pinned there now.";
  if (answer == "refused:split") return kept + "It is in a split view there.";
  if (answer == "refused:twice") return kept + "It is open there more than once.";
  if (answer == "refused:unsaved") return kept + "It may have unsaved changes.";
  if (answer == "refused:used") return kept + "It was used there a moment ago.";
  if (answer == "refused:late") return kept + "It was not online for 7 days.";
  return kept + "It could not be archived.";
}

}  // namespace crescent::archive_elsewhere

#endif  // CRESCENT_ARCHIVE_ELSEWHERE_TEXT_H_
