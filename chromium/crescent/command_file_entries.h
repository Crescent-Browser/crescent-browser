// Copyright 2026 Crescent Authors. MIT License.
// commands.jsonc as command-bar entries (issue #279, PR 5b).
//
// The file belongs to the person, not to a Profile: every Profile's command bar offers the same entries. The parsing, the checks of each entry, the limits and the
// placeholder rules are in native/core/config/commands_map.h; this file adds what needs Chromium: GURL normalization of `sites` (the same as link routing's "Site is"),
// matching what is typed against the entries, filling a URL template (with escaping) and checking the result, and the service's live reload.
//
// In the bar an entry is a row like Crescent's own actions (command_bar.cc): found by its title or an alias, offered under @actions, run with Return. A plain entry
// opens its page the way a typed page opens (a new tab; the destinations Cmd and Shift give; in a blank window and on Cmd+L, the tab the bar was opened for). A template entry (a URL with {query}) is found by title or alias too, but its row says "<title>: type what to search" and runs nothing
// until text follows the alias: "gh crescent browser" shows "Search GitHub: crescent browser" and Return opens the filled URL. An entry whose URL has {url} or {host} is
// offered only while the tab shows a web page, and one with `sites` only on those sites.
//
// Placeholders are filled when the entry RUNS, not when it is matched, and the `sites` guard and the web page {url} and {host} need are checked again then, against the tab as
// it is then. If the entry is not offered for it, or the finished address is not a valid http(s) address, the entry does nothing (the bar stays as it was) and the reason is
// logged once.
//
// The matching, filling and what the bar offers and runs (CommandBarEntryRows, PlanCommandEntryRun) are pure (tested in commands_file_smoke); everything else runs on the UI
// thread. The entries are checked once, on the config service's file sequence (ConfigService::commands_resolved); nothing here checks them again.
#ifndef CRESCENT_COMMAND_FILE_ENTRIES_H_
#define CRESCENT_COMMAND_FILE_ENTRIES_H_

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/command_bar_rank.h"
#include "crescent/command_bar_scope.h"
#include "crescent/config_service.h"
#include "crescent/link_routing.h"
#include "url/gurl.h"
#include <native/core/config/commands_map.h>

namespace crescent {

// The site as Settings' "Site is" would store it (NormalizeRouteSite), for the entries' `sites`. Safe on any thread.
std::optional<std::string> NormalizeCommandSite(std::string_view text);
config::SiteNormalizer CommandSiteNormalizer();

// The text of one row of an entry in the bar.
inline constexpr char16_t kUserCommandNeedsText[] = u"type what to search";

// A page the entry can use: an http(s) address (a pin that is not loaded is its saved address; the caller decides which address that is). Anything else gives an
// empty GURL: the entries that need a page are then not offered.
inline GURL CommandPageURL(const GURL& url) { return url.is_valid() && url.SchemeIsHTTPOrHTTPS() && !url.host().empty() ? url : GURL(); }

// Whether the entry is offered for this page (`page` is CommandPageURL's answer): an entry with {url} or {host} needs a web page, and an entry with `sites` needs the
// page to be on one of them or a subdomain (link routing's "Site is" rule, link_routing.h).
inline bool CommandEntryOffered(const config::CommandEntry& entry, const GURL& page) {
  if (entry.uses_page && !page.is_valid()) return false;
  if (entry.sites.empty()) return true;
  if (!page.is_valid()) return false;
  for (const std::string& site : entry.sites) {
    if (LinkRouteMatches({LinkRouteMatch::kSite, site, std::string()}, page)) return true;
  }
  return false;
}

// What goes into a URL for typed text: escaped as a query component, so a space is %20 and & # + = / and every non-ASCII character are escaped.
inline std::string EscapeCommandText(std::u16string_view text) { return base::EscapeQueryParamValue(base::UTF16ToUTF8(text), /*use_plus=*/false); }

// The page's address as {url} gives it to another site: without the user name and password in it and without the part after #, which would otherwise travel to the
// site the entry opens.
inline std::string CommandPageAddress(const GURL& page) {
  GURL::Replacements remove;
  remove.ClearUsername();
  remove.ClearPassword();
  remove.ClearRef();
  return page.ReplaceComponents(remove).spec();
}

// The address the entry opens: its URL with {query} (the typed text), {url} and {host} (the page) filled in, escaped. Empty (and *problem says why) unless the entry is
// still offered for `page` (its `sites`, and the web page {url} and {host} need: the check is made here, when the entry RUNS, against the tab as it is then, whatever
// the bar showed when it was matched) and the result is a valid http or https address with a host. `page` is the tab's address (CommandPageURL is applied to it).
inline GURL FillCommandEntryURL(const config::CommandEntry& entry, std::u16string_view text, const GURL& tab_page, std::string* problem = nullptr) {
  const auto fail = [&](const char* why) {
    if (problem) *problem = why;
    return GURL();
  };
  const GURL page = CommandPageURL(tab_page);
  if (entry.uses_query && text.empty()) return fail("it needs text after its alias");
  if (entry.uses_page && !page.is_valid()) return fail("it needs the tab to show a web page");
  if (!CommandEntryOffered(entry, page)) return fail("it is only offered on its own sites, and this page is not one of them");
  const std::string filled = config::FillCommandUrl(entry.url, EscapeCommandText(text), page.is_valid() ? base::EscapeQueryParamValue(CommandPageAddress(page), false) : std::string(),
                                                     page.is_valid() ? base::EscapeQueryParamValue(page.host(), false) : std::string());
  const GURL url(filled);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return fail("the address it makes is not a valid web address");
  return url;
}

// One entry found by what was typed.
struct CommandEntryMatch {
  std::string id;
  std::u16string title;  // what the row shows: the entry's title, or "<title>: <text>" for a template that has text, or "<title>: type what to search"
  std::u16string text;   // a template's typed text (after the alias), trimmed; empty when there is none
  bool runnable = true;  // false: a template with no text yet; Return does nothing
  bool is_template = false;  // the entry's URL has {query}
  int score = 0;
};

// How well the first word typed finds an entry by one of its aliases (both folded): the word is the alias, or the start of one that has at least 3 letters; anything
// after the word does not matter ("board meeting" finds "board"). A shorter start ("b") or a word that merely begins with the alias ("boards") finds nothing.
inline int CommandEntryAliasScore(std::u16string_view word, std::u16string_view alias) {
  if (word.empty() || alias.empty()) return 0;
  if (word == alias) return kCommandBarAliasScore;
  return word.size() >= 3 && alias.starts_with(word) ? kCommandBarAliasScore : 0;
}

// Whether any entry has this word (as typed, any case) as an alias. An alias in the person's file wins over a search engine's keyword with the same text, so the bar does
// not enter keyword mode for it. It does not matter where the entry is offered: the word means the entry everywhere.
inline bool CommandEntriesHaveAlias(const std::vector<config::CommandEntry>& entries, std::u16string_view word) {
  const std::u16string folded = CommandBarFold(word);
  if (folded.empty()) return false;
  for (const config::CommandEntry& entry : entries) {
    for (const std::string& alias : entry.aliases) {
      if (CommandBarFold(base::UTF8ToUTF16(alias)) == folded) return true;
    }
  }
  return false;
}

// The entries the bar offers for `typed` (the field's text as typed, not folded) on `page`, in file order, each with the score the bar ranks it by. `list_all` (the @actions
// scope with nothing typed) offers every entry that is offered for the page, unranked. Nothing matches an empty `typed` otherwise.
inline std::vector<CommandEntryMatch> MatchCommandEntries(const std::vector<config::CommandEntry>& entries, std::u16string_view typed, const GURL& page, bool list_all) {
  std::vector<CommandEntryMatch> found;
  std::u16string trimmed;
  base::TrimWhitespace(typed, base::TRIM_ALL, &trimmed);
  const std::u16string query = CommandBarFold(trimmed);
  if (query.empty() && !list_all) return found;
  // "gh crescent browser": the first word, and what follows it.
  const KeywordText split = SplitKeywordText(trimmed);
  std::u16string rest;
  base::TrimWhitespace(split.rest, base::TRIM_ALL, &rest);
  const std::u16string word = CommandBarFold(split.word);
  for (const config::CommandEntry& entry : entries) {
    if (!CommandEntryOffered(entry, page)) continue;
    const std::u16string title = base::UTF8ToUTF16(entry.title);
    CommandEntryMatch match;
    match.id = entry.id;
    match.title = title;
    match.runnable = !entry.uses_query;
    match.is_template = entry.uses_query;
    if (entry.uses_query) match.title = title + u": " + kUserCommandNeedsText;
    if (query.empty()) {
      found.push_back(std::move(match));  // @actions, nothing typed: every entry, in file order
      continue;
    }
    // A typed alias with text after it is the template being used: it leads, over the verbatim search (as an exact action name does).
    if (entry.uses_query && split.spaced && !rest.empty()) {
      bool by_alias = false;
      for (const std::string& alias : entry.aliases) by_alias = by_alias || CommandBarFold(base::UTF8ToUTF16(alias)) == word;
      if (by_alias) {
        match.text = rest;
        match.runnable = true;
        match.title = title + u": " + rest;
        match.score = kCommandBarNameStartScore + 100;
        found.push_back(std::move(match));
        continue;
      }
    }
    // The title as an action's name is found (not its aliases: a built-in action's alias may be a prefix of what is typed, an entry's must be the word typed, below).
    int score = CommandBarActionScore(query, title, {});
    for (const std::string& alias : entry.aliases) score = std::max(score, CommandEntryAliasScore(word, CommandBarFold(base::UTF8ToUTF16(alias))));
    if (!score) continue;
    // A row that cannot run (a template with no text yet) never leads: typing its exact title and Return still searches for it.
    if (!match.runnable) score = std::min(score, kCommandBarAliasScore);
    match.score = score;
    found.push_back(std::move(match));
  }
  return found;
}

// What the bar knows about itself when it lists entries (command_bar.cc fills it in; everything it decides is here, so the smoke can test it).
struct CommandBarEntryContext {
  bool pane = false;            // a split pane's bar (the new pane and the neighbour's): it has no place for a new tab, so it offers no entry
  bool off_the_record = false;  // a private window: it offers the entries as it offers Crescent's own actions
  bool actions_scope = false;   // the @actions scope: with nothing typed it lists every entry that is offered here
};

// The rows of entries the bar shows for the text typed in its field, on the tab showing `tab_page` (any address; CommandPageURL is applied).
inline std::vector<CommandEntryMatch> CommandBarEntryRows(const std::vector<config::CommandEntry>& entries, const CommandBarEntryContext& context, std::u16string_view typed,
                                                           const GURL& tab_page) {
  if (context.pane || entries.empty()) return {};
  return MatchCommandEntries(entries, typed, CommandPageURL(tab_page), context.actions_scope && CommandBarFold(typed).empty());
}

// What Return does on a row of an entry. kNothing: the row cannot run (a template with no text), or the address does not come out valid, or the entry is not offered for
// this tab any more (its sites, or the web page it needs: the guard is checked again now, whatever the bar showed when the row was found); `problem` says why in the last
// two cases. kRebuild: the entry is gone (the file changed while the bar was open): nothing runs and the list is made again. kOpen: open `url`.
struct CommandEntryRun {
  enum class Kind { kNothing, kRebuild, kOpen };
  Kind kind = Kind::kNothing;
  GURL url;
  std::string problem;
};
inline CommandEntryRun PlanCommandEntryRun(const config::CommandEntry* entry, bool runnable, std::u16string_view text, const GURL& tab_page) {
  CommandEntryRun run;
  if (!runnable) return run;
  if (!entry) {
    run.kind = CommandEntryRun::Kind::kRebuild;
    return run;
  }
  run.url = FillCommandEntryURL(*entry, text, tab_page, &run.problem);
  if (run.url.is_valid()) run.kind = CommandEntryRun::Kind::kOpen;
  return run;
}

// The entries of commands.jsonc and what is wrong with the file, as the browser's one config service last read them.
class CommandFileEntries : public ConfigObserver {
 public:
  static CommandFileEntries& Get();
  CommandFileEntries(const CommandFileEntries&) = delete;
  CommandFileEntries& operator=(const CommandFileEntries&) = delete;

  // Follows `service`'s commands.jsonc from now on (its current value is taken at once when it has been loaded).
  void Attach(ConfigService* service);
  // Stops following `service` (a different one stays attached). The entries stay until the next attach.
  void Detach(ConfigService* service);
  // Tests only: no service, no entries.
  void ResetForTesting();

  // The entries that read cleanly, in order, and what is wrong with the rest of the file.
  const std::vector<config::CommandEntry>& entries() const { return entries_; }
  const std::vector<std::string>& warnings() const { return warnings_; }
  size_t more_warnings() const { return more_warnings_; }
  // The entry with this id, or null.
  const config::CommandEntry* Find(std::string_view id) const;

  // `callback` runs after the entries or their warnings changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);

  // Logs, once for each id, why an entry did nothing. A later change of the file makes it say so again.
  void LogRefusedOnce(const std::string& id, const std::string& problem);

  // ConfigObserver
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override;

 private:
  friend class base::NoDestructor<CommandFileEntries>;
  CommandFileEntries();
  ~CommandFileEntries() override;

  // Returns whether the entries or their warnings are different from before.
  bool Apply(const config::CommandsResolved& resolved);

  raw_ptr<ConfigService> service_ = nullptr;
  std::vector<config::CommandEntry> entries_;
  std::vector<std::string> warnings_;
  size_t more_warnings_ = 0;
  std::vector<std::string> logged_;
  base::RepeatingClosureList subscribers_;
  SEQUENCE_CHECKER(sequence_checker_);
};

}  // namespace crescent

#endif  // CRESCENT_COMMAND_FILE_ENTRIES_H_
