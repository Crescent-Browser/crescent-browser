// Copyright 2026 Crescent Authors. MIT License.
// What a person reads when they archive a tab that is open on another computer (crescent/archive_elsewhere.h). Pure text, checked by other_computers_smoke.
#ifndef CRESCENT_ARCHIVE_ELSEWHERE_TEXT_H_
#define CRESCENT_ARCHIVE_ELSEWHERE_TEXT_H_

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

// The "×", its tooltip and its name for a screen reader; the same in the row's menu; and Undo.
inline std::string CrossText(std::string_view title, std::string_view name) { return "Archive " + Quoted(title) + " on " + std::string(name); }
inline std::string MenuText(std::string_view name) { return "Archive on " + std::string(name) + "…"; }
inline std::string UndoText(std::string_view title) { return "Undo archiving " + Quoted(title); }
inline std::string NotSentText(std::string_view title) { return Quoted(title) + " was not archived. Try again in a moment."; }

// What a row says while a request waits: only what is known.
// `queued`: the request has not left this computer. `heard`: when the other computer last changed something in the library, 0 when not known.
inline constexpr int64_t kAskingMs = 30 * 1000;
inline std::string WaitingText(std::string_view name, int64_t asked, int64_t now, bool queued, int64_t heard) {
  if (now - asked < kAskingMs) return "Archiving on " + std::string(name) + "…";
  if (queued) return "Will be sent when this computer is online";
  if (heard > asked) return "Waiting for " + std::string(name) + " to archive it";
  return "Will be archived when " + std::string(name) + " is online";
}

// Whether the page is still an open tab there, so that its row stays and says why.
inline bool StaysOpen(std::string_view answer) { return answer != "done" && answer != "refused:gone" && answer != "refused:pinned" && answer != "refused:unlisted"; }

// The answer in words. `what`: the page, quoted, or "it" ("It" for a page that is closed) on the page's own row.
inline std::string AnswerText(std::string_view answer, const std::string& what, const std::string& name) {
  const std::string kept = name + " kept " + (what == "It" ? "it" : what) + " open. ";
  if (answer == "done") return what + " was archived on " + name + ".";
  if (answer == "refused:gone") return what + " was closed on " + name + " already.";
  if (answer == "refused:unlisted") return what + " is no longer listed on " + name + ".";  // (this computer's own finding: it cannot know why)
  if (answer == "refused:moved") return kept + "That tab shows another page now.";
  if (answer == "refused:pinned") return kept + "It is pinned there now.";
  if (answer == "refused:split") return kept + "It is in a split view there.";
  if (answer == "refused:twice") return kept + "It is open there more than once.";
  if (answer == "refused:unsaved") return kept + "It may have unsaved changes.";
  if (answer == "refused:busy") return kept + "It is busy there: sound, a call, a download or developer tools.";
  if (answer == "refused:loaded") return kept + "It is set to Keep Loaded there.";
  if (answer == "refused:used") return kept + "It was used there recently.";
  if (answer == "refused:late") return "There was no answer from " + name + " in 7 days. " + (what == "it" ? "The page" : what) + " stays open there.";
  return kept + "It could not be archived.";
}

inline std::string Pages(size_t count) { return std::to_string(count) + (count == 1 ? " page" : " pages"); }

// Several answers at once are one notice.
struct Told {
  std::string key, answer, title, name;  // `key`: the request's
};
// A later word about the same request takes the place of the earlier one: a page counts once.
inline void AddTold(std::vector<Told>* told, Told one) {
  for (Told& before : *told) {
    if (before.key != one.key) continue;
    before = std::move(one);
    return;
  }
  told->push_back(std::move(one));
}
inline std::string SummaryText(const std::vector<Told>& told) {
  if (told.empty()) return std::string();
  if (told.size() == 1) return AnswerText(told[0].answer, Quoted(told[0].title), told[0].name);
  std::set<std::string> names;
  size_t done = 0, gone = 0, unlisted = 0;
  for (const Told& one : told) {
    names.insert(one.name);
    done += one.answer == "done";
    gone += one.answer == "refused:gone";
    unlisted += one.answer == "refused:unlisted";
  }
  const std::string where = names.size() == 1 ? *names.begin() : "your other computers";
  const size_t kept = told.size() - done - gone - unlisted;
  std::string text;
  const auto add = [&](size_t count, const std::string& words) {
    if (count) text += (text.empty() ? "" : ", ") + (text.empty() ? Pages(count) : std::to_string(count)) + " " + words;
  };
  add(done, "archived");
  add(gone, "closed already");
  add(unlisted, "no longer listed");
  add(kept, "kept open");
  return text + " on " + where + ".";
}

// On the computer that had the tab: its one quiet notice, and what its Archive entry says.
struct Taken {
  std::string title, name;  // `name`: the computer that asked
};
inline std::string ArchivedFromText(std::string_view name) { return "Archived from " + std::string(name); }
// The same page in the Archive of the computer that asked.
inline std::string ArchivedOnText(std::string_view name) { return "Archived on " + std::string(name); }
inline std::string TakenText(const std::vector<Taken>& taken) {
  if (taken.empty()) return std::string();
  std::set<std::string> names;
  for (const Taken& one : taken) names.insert(one.name);
  return ArchivedFromText(names.size() == 1 ? *names.begin() : "your other computers") + ": " + (taken.size() == 1 ? ShortTitle(taken[0].title) : Pages(taken.size()));
}

}  // namespace crescent::archive_elsewhere

#endif  // CRESCENT_ARCHIVE_ELSEWHERE_TEXT_H_
