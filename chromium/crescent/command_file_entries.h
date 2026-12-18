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
// offered only while the tab shows a web page, and one with `sites` only on those sites. A `run` or `steps` entry's `sites` are checked when it runs (command_actions.h),
// whether a row, a key or a step asked for it.
//
// Placeholders are filled when the entry RUNS, not when it is matched, and the `sites` guard and the web page {url} and {host} need are checked again then, against the tab as
// it is then. If the entry is not offered for it, or the finished address is not a valid http(s) address, the entry does nothing (the bar stays as it was) and the reason is
// logged once.
//
// The other kinds (`open`, `steps` and `run`) are rows of the bar too: the bar finds them like a url entry, says "Command" next to them and the key their keybindings.toml
// line gives them, and runs them through command_actions.h. A row that cannot run now says why after its title ("Add Page to Notes: turn on Run my programs"; CommandEntryWaitText).
// A `provider` entry is found the same way, as one row "<title>: type what to search" that runs nothing. Once its alias, a space and at least `min_chars` characters are
// typed (CommandProviderAsked), that row gives way to the rows its program prints (command_providers.h).
// A private or guest window does not offer an entry that would hand the page's address, host or title to a program (config::CommandGivesPageTextToProgram). Its `url` and
// `open` entries, and the `open` steps of its chains, work there as in a normal window.
//
// The matching, filling and what the bar offers and runs (CommandBarEntryRows, PlanCommandEntryRun) are pure (tested in commands_file_smoke); everything else runs on the UI
// thread. The entries are checked once, on the config service's file sequence (ConfigService::commands_resolved); nothing here checks them again.
#ifndef CRESCENT_COMMAND_FILE_ENTRIES_H_
#define CRESCENT_COMMAND_FILE_ENTRIES_H_

#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/command_bar_rank.h"
#include "crescent/command_bar_scope.h"
#include "crescent/config_service.h"
#include "crescent/link_routing.h"
#include "crescent/menu_bar.h"
#include "url/gurl.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/program_rules.h>
#include <native/core/config/provider_rows.h>
#include <native/core/config/templates.h>

namespace crescent {

// The site as Settings' "Site is" would store it (NormalizeRouteSite), for the entries' `sites`. Safe on any thread.
std::optional<std::string> NormalizeCommandSite(std::string_view text);
config::SiteNormalizer CommandSiteNormalizer();

// A page the entry can use: an http(s) address (a pin that is not loaded is its saved address; the caller decides which address that is). Anything else gives an
// empty GURL: the entries that need a page are then not offered.
inline GURL CommandPageURL(const GURL& url) { return url.is_valid() && url.SchemeIsHTTPOrHTTPS() && !url.host().empty() ? url : GURL(); }

// Why an entry did nothing on this page, wherever that is said.
inline constexpr char kCommandNeedsWebPage[] = "it needs the tab to show a web page";
inline constexpr char kCommandNotOnItsSites[] = "it is only offered on its own sites, and this page is not one of them";

// Whether `sites` let an entry run on this page (`page` is CommandPageURL's answer): none written, or the page is on one of them or a subdomain (link routing's "Site is"
// rule, link_routing.h).
inline bool CommandSiteAllows(const std::vector<std::string>& sites, const GURL& page) {
  if (sites.empty()) return true;
  if (!page.is_valid()) return false;
  for (const std::string& site : sites) {
    if (LinkRouteMatches({LinkRouteMatch::kSite, site, std::string()}, page)) return true;
  }
  return false;
}

// Why what needs this page cannot run on it, or empty: `uses_page` is a {url} or {host} in the address it opens, `sites` its entry's own.
inline std::string CommandPageProblem(bool uses_page, const std::vector<std::string>& sites, const GURL& page) {
  if (uses_page && !page.is_valid()) return kCommandNeedsWebPage;
  return CommandSiteAllows(sites, page) ? std::string() : std::string(kCommandNotOnItsSites);
}

// Whether the entry is offered for this page: an entry with {url} or {host} needs a web page, and an entry with `sites` needs the page to be on one of them.
inline bool CommandEntryOffered(const config::CommandEntry& entry, const GURL& page) { return CommandPageProblem(entry.uses_page, entry.sites, page).empty(); }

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
  if (entry.uses_page && !page.is_valid()) return fail(kCommandNeedsWebPage);
  if (!CommandEntryOffered(entry, page)) return fail(kCommandNotOnItsSites);
  const std::string filled = config::FillCommandUrl(entry.url, EscapeCommandText(text), page.is_valid() ? base::EscapeQueryParamValue(CommandPageAddress(page), false) : std::string(),
                                                     page.is_valid() ? base::EscapeQueryParamValue(page.host(), false) : std::string());
  const GURL url(filled);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return fail("the address it makes is not a valid web address");
  return url;
}

// The address an `open` page opens: its url with {query}, {url}, {host} and {title} filled in, each one escaped as a query component. The same rules as FillCommandEntryURL,
// checked when it runs: Empty (and *problem says why) unless the page the entry needs is there and the result is a valid http or https address with a host (the host of the
// template is literal, so a placeholder can only fill the path, the query or the fragment). `title` is the tab's title: text the page chose, and an empty one is a value.
// `row` is the row chosen in a provider's list, for {value} and {label}; with one, an empty {query} is a value too (min_chars 0).
inline GURL FillOpenSpecURL(const config::OpenSpec& open, std::u16string_view text, const GURL& tab_page, std::u16string_view title, std::string* problem = nullptr,
                            const config::ProviderChoice* row = nullptr) {
  const auto fail = [&](const char* why) {
    if (problem) *problem = why;
    return GURL();
  };
  const GURL page = CommandPageURL(tab_page);
  if (open.uses_query && text.empty() && !row) return fail("it needs text after its alias");
  if (open.uses_page && !page.is_valid()) return fail(kCommandNeedsWebPage);
  config::TemplateValues values;
  values.query = EscapeCommandText(text);
  if (row) {
    values.value = base::EscapeQueryParamValue(row->value, false);
    values.label = base::EscapeQueryParamValue(row->label, false);
  }
  if (page.is_valid()) {
    values.url = base::EscapeQueryParamValue(CommandPageAddress(page), false);
    values.host = base::EscapeQueryParamValue(page.host(), false);
  }
  values.title = EscapeCommandText(title);
  const GURL url(config::FillTemplate(open.url, values));
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return fail("the address it makes is not a valid web address");
  return url;
}

// Whether the entry is offered in this window: for this page (CommandEntryOffered) and, in a private or guest window, only when it does not hand the page's text to a
// program.
inline bool CommandOfferedHere(const config::CommandEntry& entry, const std::vector<config::CommandEntry>& entries, const GURL& page, bool off_the_record) {
  return CommandEntryOffered(entry, page) && !(off_the_record && config::CommandGivesPageTextToProgram(entry, entries));
}

// Why an entry cannot run now, as the words that follow its title in a row ("turn on Run my programs"), or empty when it can. `programs_refusal` is
// config::ProgramStartRefusal (empty when programs can run); `places` is what the browser fills a path with (CommandContext), and CommandPlaceProblem judges the entry's
// places by it.
inline std::string CommandEntryWaitText(const config::CommandEntry& entry, const std::vector<config::CommandEntry>& entries, const std::string& programs_refusal,
                                        const config::CommandContext& places) {
  if (!programs_refusal.empty() && config::CommandRunsProgram(entry, entries)) {
    return programs_refusal == config::kProgramsSwitchMessage ? std::string("turn on Run my programs") : programs_refusal;
  }
  return config::CommandPlaceProblem(entry, entries, places);
}

// One entry found by what was typed.
struct CommandEntryMatch {
  std::string id;
  std::u16string title;  // what the row shows: the entry's title, or "<title>: <text>" for a template that has text, or "<title>: type what to search"
  std::u16string text;   // a template's typed text (after the alias), trimmed; empty when there is none
  bool runnable = true;  // false: a template with no text yet, or an entry that cannot run now (`waits`); Return does nothing
  bool is_template = false;  // the entry's URL has {query}
  std::string waits;     // why the entry cannot run now ("turn on Run my programs"); empty when it can. The title then ends with it
  bool leads = false;    // a provider that was asked for by its alias and a space and cannot run: this row says why, in the place of its rows
  int score = 0;
};

// What the matching asks of the window besides the typed text.
struct CommandMatchOptions {
  // A private or guest window: an entry that would hand the page's address, host or title to a program is not offered (CommandOfferedHere).
  bool off_the_record = false;
  // Why an entry cannot run now, or empty (CommandEntryWaitText). Not set: every offered entry can.
  std::function<std::string(const config::CommandEntry&)> wait_text;
  // The bar shows the rows of a provider here (its own list, not a pane's bar and not inside a scope): the provider whose rows are asked for has no row of its own.
  bool provider_rows = false;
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
// An alias that menus.toml gives an entry counts as the entry's own, and so does the alias of an entry that menus.toml hides: hidden takes an entry out of search and lists,
// and its alias followed by a space still selects it, so the word still means the entry.
inline bool CommandEntriesHaveAlias(const std::vector<config::CommandEntry>& entries, std::u16string_view word, const config::MenusResolved* menus = nullptr) {
  const std::u16string folded = CommandBarFold(word);
  if (folded.empty()) return false;
  for (const config::CommandEntry& entry : entries) {
    const config::MenuNode* over = MenuOverride(menus, entry.id);
    for (const std::string& alias : entry.aliases) {
      if (CommandBarFold(base::UTF8ToUTF16(alias)) == folded) return true;
    }
    if (!over) continue;
    for (const std::string& alias : over->aliases) {
      if (CommandBarFold(base::UTF8ToUTF16(alias)) == folded) return true;
    }
  }
  return false;
}

// What selects an entry that menus.toml hides: its alias (its own or menus.toml's) and a space, "doc " or "doc what is a monad". Nothing else does: a hidden entry is not
// found by its title, and an entry with no alias (only an entry that has no {query} can lack one) is reached by its key, which runs it. These are folded.
inline std::vector<std::u16string> CommandEntrySelectors(const config::CommandEntry& entry, const config::MenuNode* over) {
  std::vector<std::u16string> words;
  for (const std::string& alias : entry.aliases) words.push_back(CommandBarFold(base::UTF8ToUTF16(alias)));
  if (over) {
    for (const std::string& alias : over->aliases) words.push_back(CommandBarFold(base::UTF8ToUTF16(alias)));
  }
  return words;
}

// The word a key bound to the entry types into the bar, before a space: its first alias, else the first one menus.toml gave it. A search entry always has one (the core
// refuses a template with no alias), and a hidden entry is selected by exactly these words (CommandEntrySelectors). Empty when the entry has none.
inline std::u16string CommandEntryKeyWord(const config::CommandEntry& entry, const config::MenuNode* over) {
  if (!entry.aliases.empty()) return base::UTF8ToUTF16(entry.aliases.front());
  if (over && !over->aliases.empty()) return base::UTF8ToUTF16(over->aliases.front());
  return std::u16string();
}

// What a key bound to an entry hands the bar that it opens: the entry, and the word it typed. The word alone does not say what the key meant: two entries can share an alias
// (one hidden, one not), and a Crescent action or a page from history can be named by the same word. While the first word typed is still that word, the entry the key was
// bound to leads the whole list (kCommandBarBoundEntryScore). Editing the word drops it. `word` is folded.
inline std::string CommandEntryBoundTo(const std::string& id, std::u16string_view word, std::u16string_view typed) {
  if (id.empty() || word.empty()) return std::string();
  std::u16string lead;
  base::TrimWhitespace(typed, base::TRIM_LEADING, &lead);
  const KeywordText split = SplitKeywordText(lead);
  return split.spaced && CommandBarFold(split.word) == word ? id : std::string();
}

// The score of the entry that a key was bound to, while the first word typed is still the key's word. It is the highest a score can be, so nothing is ahead of it: not the
// entries that share the alias, not an action named by the same word (the exact name of "Settings" scores 1400), not a page of the history or an autocomplete match, however
// many hits it has. The bar cuts its list of actions and merges it with the other results by score, so this one number puts the row first in both. The rows below it keep their
// order. The row is selected at first like any first row; if the arrow keys move the selection, the bar keeps where it was moved.
inline constexpr int kCommandBarBoundEntryScore = std::numeric_limits<int>::max();

// How many characters `text` has: a surrogate pair is one.
inline size_t CommandCharacterCount(std::u16string_view text) {
  return static_cast<size_t>(std::ranges::count_if(text, [](char16_t unit) { return (unit & 0xFC00) != 0xDC00; }));
}

// The provider whose program the typed text asks, or null: the first word is its alias, exactly (its own or menus.toml's), a space follows it, what comes after (without
// the spaces at its ends, given in `query`) has at least `min_chars` characters, and the entry is offered here and can run now. The first such entry of the file.
inline const config::CommandEntry* CommandProviderAsked(const std::vector<config::CommandEntry>& entries, std::u16string_view typed, const GURL& page,
                                                       const config::MenusResolved* menus, const CommandMatchOptions& options, std::u16string* query) {
  if (!options.provider_rows) return nullptr;
  std::u16string lead;
  base::TrimWhitespace(typed, base::TRIM_LEADING, &lead);
  const KeywordText split = SplitKeywordText(lead);
  if (!split.spaced) return nullptr;
  const std::u16string word = CommandBarFold(split.word);
  std::u16string rest;
  base::TrimWhitespace(split.rest, base::TRIM_ALL, &rest);
  for (const config::CommandEntry& entry : entries) {
    if (entry.kind != config::CommandKind::kProvider) continue;
    const std::vector<std::u16string> selectors = CommandEntrySelectors(entry, MenuOverride(menus, entry.id));
    if (std::find(selectors.begin(), selectors.end(), word) == selectors.end()) continue;
    if (CommandCharacterCount(rest) < static_cast<size_t>(std::max(0, entry.provider.min_chars))) continue;
    if (!CommandOfferedHere(entry, entries, page, options.off_the_record)) continue;
    if (options.wait_text && !options.wait_text(entry).empty()) continue;
    if (query) *query = rest;
    return &entry;
  }
  return nullptr;
}

// The entries the bar offers for `typed` (the field's text as typed, not folded) on `page`, in file order, each with the score the bar ranks it by. `list_all` (the @actions
// scope with nothing typed) offers every entry that is offered for the page, unranked. Nothing matches an empty `typed` otherwise. A provider's row never runs: it says what
// to type, or why the provider cannot run, and it is left out when the provider's own rows are asked for (CommandProviderAsked). `menus` (menus.toml) can
// give an entry a new title, which the row then shows and which finds it with its own title, and more aliases. With `hidden = true` the entry is out of title search, of
// @actions and of every list, and is still selected by its alias and a space (CommandEntrySelectors) and by its key: a key bound to a hidden search entry opens the bar with
// its word and a space typed, and that finds it. `bound_id` (CommandEntryBoundTo; empty: none) is the entry a key opened the bar for: its row has kCommandBarBoundEntryScore,
// which leads every other row of the bar, those of this list and the bar's own, even a template that waits for text.
inline std::vector<CommandEntryMatch> MatchCommandEntries(const std::vector<config::CommandEntry>& entries, std::u16string_view typed, const GURL& page, bool list_all,
                                                           const config::MenusResolved* menus = nullptr, std::string_view bound_id = std::string_view(),
                                                           const CommandMatchOptions& options = CommandMatchOptions()) {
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
  // What selects a hidden entry, worked out once for the whole list: the first word typed, as typed (a trailing space is what says the word is over, so the text is not
  // trimmed at its end), and what follows it. An alias is one word, so only the first word can be one.
  std::u16string lead;
  base::TrimWhitespace(typed, base::TRIM_LEADING, &lead);
  const KeywordText lead_split = SplitKeywordText(lead);
  const std::u16string lead_word = lead_split.spaced ? CommandBarFold(lead_split.word) : std::u16string();
  std::u16string lead_rest;
  base::TrimWhitespace(lead_split.rest, base::TRIM_ALL, &lead_rest);
  // The entry a key opened the bar for leads: whatever else the word finds, and whatever else the bar lists.
  const auto led = [bound_id](const config::CommandEntry& entry, int score) { return !bound_id.empty() && entry.id == bound_id ? kCommandBarBoundEntryScore : score; };
  const config::CommandEntry* asked = CommandProviderAsked(entries, typed, page, menus, options, nullptr);
  // A provider that cannot run, asked for by its alias and a space where its rows would be listed (and no other provider is asked): the row that says why has the score of
  // a provider's first row, unless a key's entry is ahead of it (CommandBarMergeOrderLed holds the other results below it).
  const auto explain = [&](const config::CommandEntry& entry, CommandEntryMatch& row) {
    if (asked || !options.provider_rows || entry.kind != config::CommandKind::kProvider || row.waits.empty() || lead_word.empty()) return;
    const std::vector<std::u16string> selectors = CommandEntrySelectors(entry, MenuOverride(menus, entry.id));
    if (std::find(selectors.begin(), selectors.end(), lead_word) == selectors.end()) return;
    row.leads = true;
    row.score = std::max(row.score, kCommandBarProviderScore);
  };
  for (const config::CommandEntry& entry : entries) {
    if (&entry == asked || !CommandOfferedHere(entry, entries, page, options.off_the_record)) continue;
    // A provider takes text as a template does, and unlike one it is never run from this row.
    const bool provider = entry.kind == config::CommandKind::kProvider;
    const bool takes_text = provider || entry.uses_query;
    const bool template_runs = entry.uses_query && !provider;
    const config::MenuNode* over = MenuOverride(menus, entry.id);
    const std::u16string own_title = base::UTF8ToUTF16(entry.title);
    const std::u16string title = MenuShownName(over, own_title);
    CommandEntryMatch match;
    match.id = entry.id;
    match.title = title;
    match.runnable = !takes_text;
    match.is_template = takes_text;
    if (takes_text) match.title = title + u": " + kUserCommandNeedsText;
    // An entry that cannot run now says why after its title, in place of what a template says about its text, and never leads the list (but the one a key was bound to does).
    const std::string waits = options.wait_text ? options.wait_text(entry) : std::string();
    const auto settle = [&waits, &title](CommandEntryMatch& row) {
      if (waits.empty()) return;
      row.runnable = false;
      row.waits = waits;
      row.title = title + u": " + base::UTF8ToUTF16(waits);
    };
    if (MenuHides(over)) {
      // Out of title search, @actions and every list: only its alias and a space select it.
      if (lead_word.empty()) continue;
      const std::vector<std::u16string> selectors = CommandEntrySelectors(entry, over);
      if (std::find(selectors.begin(), selectors.end(), lead_word) == selectors.end()) continue;
      match.score = kCommandBarAliasScore;
      if (template_runs && !lead_rest.empty()) {
        match.text = lead_rest;
        match.runnable = true;
        match.title = title + u": " + lead_rest;
        match.score = kCommandBarNameStartScore + 100;
      }
      settle(match);
      if (!match.runnable) match.score = std::min(match.score, kCommandBarAliasScore);
      explain(entry, match);
      match.score = led(entry, match.score);
      found.push_back(std::move(match));
      continue;
    }
    if (query.empty()) {
      settle(match);
      found.push_back(std::move(match));  // @actions, nothing typed: every entry, in file order
      continue;
    }
    // A typed alias with text after it is the template being used: it leads, over the verbatim search (as an exact action name does).
    if (template_runs && split.spaced && !rest.empty()) {
      bool by_alias = false;
      for (const std::string& alias : entry.aliases) by_alias = by_alias || CommandBarFold(base::UTF8ToUTF16(alias)) == word;
      if (over) {
        for (const std::string& alias : over->aliases) by_alias = by_alias || CommandBarFold(base::UTF8ToUTF16(alias)) == word;
      }
      if (by_alias) {
        match.text = rest;
        match.runnable = true;
        match.title = title + u": " + rest;
        settle(match);
        match.score = led(entry, match.runnable ? kCommandBarNameStartScore + 100 : kCommandBarAliasScore);
        found.push_back(std::move(match));
        continue;
      }
    }
    // The title as an action's name is found (not its aliases: a built-in action's alias may be a prefix of what is typed, an entry's must be the word typed, below).
    int score = CommandBarActionScore(query, title, {});
    if (over) {
      // Typing the entry's own title still finds a renamed entry, and the new aliases find it as its own do.
      score = std::max(score, CommandBarActionScore(query, own_title, {}));
      for (const std::string& alias : over->aliases) score = std::max(score, CommandEntryAliasScore(word, CommandBarFold(base::UTF8ToUTF16(alias))));
    }
    for (const std::string& alias : entry.aliases) score = std::max(score, CommandEntryAliasScore(word, CommandBarFold(base::UTF8ToUTF16(alias))));
    if (!score) continue;
    // A row that cannot run (a template with no text yet) never leads: typing its exact title and Return still searches for it. The one a key was bound to does: the key
    // opened the bar to type its text, and Return with none does nothing (led, below).
    settle(match);
    if (!match.runnable) score = std::min(score, kCommandBarAliasScore);
    match.score = led(entry, score);
    explain(entry, match);
    found.push_back(std::move(match));
  }
  return found;
}

// The row of one entry listed whole, as a row of a group in menus.toml shows it: nothing is typed, so a template says what to type and runs nothing. None for a provider,
// which no menu row runs (config::CommandRunsFromKey), and for an entry that is not offered for this tab's page.
inline std::optional<CommandEntryMatch> CommandEntryListRow(const config::CommandEntry& entry, const GURL& tab_page, const std::vector<config::CommandEntry>& entries = {},
                                                            const CommandMatchOptions& options = CommandMatchOptions()) {
  if (!config::CommandRunsFromKey(entry) || !CommandOfferedHere(entry, entries, CommandPageURL(tab_page), options.off_the_record)) return std::nullopt;
  CommandEntryMatch match;
  match.id = entry.id;
  match.title = base::UTF8ToUTF16(entry.title);
  match.runnable = !entry.uses_query;
  match.is_template = entry.uses_query;
  if (entry.uses_query) match.title += u": " + std::u16string(kUserCommandNeedsText);
  const std::string waits = options.wait_text ? options.wait_text(entry) : std::string();
  if (!waits.empty()) {
    match.runnable = false;
    match.waits = waits;
    match.title = base::UTF8ToUTF16(entry.title) + u": " + base::UTF8ToUTF16(waits);
  }
  return match;
}

// What a key bound to an entry does (RunCommandFileEntry in command_bar.cc does exactly this): a search entry that is offered here opens the bar with its word and a space
// typed, so the bar waits for the text; any other entry just runs. The word is CommandEntryKeyWord, which a hidden entry is selected by.
struct CommandEntryKeyPlan {
  bool bar_waits_for_text = false;
  std::u16string prefill;  // the word and a space; nothing typed when the entry has no word (it always has: the core refuses a search entry with no alias)
  std::string bound_id;    // the entry the bar was opened for (CommandEntryBoundTo), while the first word typed is still `bound_word`
  std::u16string bound_word;  // folded
};
inline CommandEntryKeyPlan PlanCommandEntryKey(const config::CommandEntry& entry, const config::MenuNode* over, const GURL& tab_page) {
  CommandEntryKeyPlan plan;
  if (entry.uses_query && CommandEntryOffered(entry, CommandPageURL(tab_page))) {
    plan.bar_waits_for_text = true;
    const std::u16string word = CommandEntryKeyWord(entry, over);
    if (!word.empty()) {
      plan.prefill = word + u" ";
      plan.bound_id = entry.id;
      plan.bound_word = CommandBarFold(word);
    }
  }
  return plan;
}

// What the bar knows about itself when it lists entries (command_bar.cc fills it in; everything it decides is here, so the smoke can test it).
struct CommandBarEntryContext {
  bool pane = false;            // a split pane's bar (the new pane and the neighbour's): it has no place for a new tab, so it offers no entry
  bool off_the_record = false;  // a private or guest window: it offers every entry that does not hand the page's address, host or title to a program (CommandOfferedHere)
  bool actions_scope = false;   // the @actions scope: with nothing typed it lists every entry that is offered here
  bool provider_rows = false;   // the bar shows providers' rows here (CommandMatchOptions::provider_rows)
};

// The rows of entries the bar shows for the text typed in its field, on the tab showing `tab_page` (any address; CommandPageURL is applied).
inline std::vector<CommandEntryMatch> CommandBarEntryRows(const std::vector<config::CommandEntry>& entries, const CommandBarEntryContext& context, std::u16string_view typed,
                                                           const GURL& tab_page, const config::MenusResolved* menus = nullptr, std::string_view bound_id = std::string_view(),
                                                           std::function<std::string(const config::CommandEntry&)> wait_text = nullptr) {
  if (context.pane || entries.empty()) return {};
  CommandMatchOptions options;
  options.off_the_record = context.off_the_record;
  options.wait_text = std::move(wait_text);
  options.provider_rows = context.provider_rows;
  return MatchCommandEntries(entries, typed, CommandPageURL(tab_page), context.actions_scope && CommandBarFold(typed).empty(), menus, bound_id, options);
}

// What Return does on a row of an entry. kNothing: the row cannot run (a template with no text, or an entry that waits: `waits`), or the address does not come out valid, or
// the entry is not offered for this tab any more (its sites, or the web page it needs: the guard is checked again now, whatever the bar showed when the row was found), or
// this is a private window and the entry would hand the page's text to a program; `problem` says why in the last three cases. kRebuild: the entry is gone (the file changed while the bar
// was open): nothing runs and the list is made again. kOpen: open `url` the way a typed page opens (a `url` entry, and an `open` entry that names no place to open it in).
// kPlaced: an `open` entry that names `in`, a Space or a path: command_actions.h runs it. kSteps and kRun: command_actions.h runs the chain or the program; whatever it
// refuses there it says in a notice.
struct CommandEntryRun {
  enum class Kind { kNothing, kRebuild, kOpen, kPlaced, kSteps, kRun };
  Kind kind = Kind::kNothing;
  GURL url;
  std::string problem;
};

// What the plan needs to know of the window besides the tab's address.
struct CommandPlanFacts {
  std::u16string title;        // the tab's title, for {title}
  bool off_the_record = false;  // a private or guest window
  raw_ptr<const std::vector<config::CommandEntry>> entries = nullptr;  // the list a step's entry is looked up in
  std::optional<config::ProviderChoice> row;  // the row chosen in a provider's list
};
inline CommandEntryRun PlanCommandEntryRun(const config::CommandEntry* entry, bool runnable, std::u16string_view text, const GURL& tab_page,
                                           const CommandPlanFacts& facts = CommandPlanFacts()) {
  CommandEntryRun run;
  if (!runnable) return run;
  if (!entry) {
    run.kind = CommandEntryRun::Kind::kRebuild;
    return run;
  }
  const std::vector<config::CommandEntry> none;
  if (facts.off_the_record && config::CommandGivesPageTextToProgram(*entry, facts.entries ? *facts.entries : none)) {
    run.problem = "it is not offered in a private window";
    return run;
  }
  switch (entry->kind) {
    case config::CommandKind::kUrl:
      run.url = FillCommandEntryURL(*entry, text, tab_page, &run.problem);
      if (run.url.is_valid()) run.kind = CommandEntryRun::Kind::kOpen;
      break;
    case config::CommandKind::kOpen: {
      if (!entry->open.path.empty() || entry->open.in_set || !entry->open.space.empty()) {
        run.kind = CommandEntryRun::Kind::kPlaced;
        break;
      }
      run.problem = CommandPageProblem(entry->uses_page, entry->sites, CommandPageURL(tab_page));
      if (!run.problem.empty()) break;
      run.url = FillOpenSpecURL(entry->open, text, tab_page, facts.title, &run.problem);
      if (run.url.is_valid()) run.kind = CommandEntryRun::Kind::kOpen;
      break;
    }
    case config::CommandKind::kSteps:
      run.kind = CommandEntryRun::Kind::kSteps;
      break;
    case config::CommandKind::kRun:
      run.kind = CommandEntryRun::Kind::kRun;
      break;
    case config::CommandKind::kProvider: {
      if (!facts.row) {
        run.problem = "a provider runs only from a row of its list";
        break;
      }
      run.problem = CommandPageProblem(/*uses_page=*/false, entry->sites, CommandPageURL(tab_page));
      if (!run.problem.empty()) break;
      switch (entry->provider.action) {
        case config::ProviderAction::kOpenAddress: {
          // The value is opened as it is: an http(s) address with no login, which the rows were held to when they were read, and which is asked again here.
          const GURL url(facts.row->value);
          if (!config::IsPlainWebAddress(facts.row->value) || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.host().empty()) {
            run.problem = "the row's value is not a web address";
            break;
          }
          run.url = url;
          run.kind = CommandEntryRun::Kind::kOpen;
          break;
        }
        case config::ProviderAction::kOpen:
          if (!entry->open.path.empty() || entry->open.in_set || !entry->open.space.empty()) {
            run.kind = CommandEntryRun::Kind::kPlaced;
            break;
          }
          run.url = FillOpenSpecURL(entry->open, base::UTF8ToUTF16(facts.row->query), tab_page, facts.title, &run.problem, &*facts.row);
          if (run.url.is_valid()) run.kind = CommandEntryRun::Kind::kOpen;
          break;
        case config::ProviderAction::kRun:
          run.kind = CommandEntryRun::Kind::kRun;
          break;
        case config::ProviderAction::kSteps:
          run.kind = CommandEntryRun::Kind::kSteps;
          break;
      }
      break;
    }
  }
  return run;
}

// What pressing a key bound to an entry does on this tab (RunCommandFileEntry in command_bar.cc does exactly this). kNotOffered: a private or guest window, and the entry
// would hand the page's text to a program; a notice says so. kWaitInBar: a search entry, so the bar opens with `bar` and waits for the text. kRunner: command_actions.h
// runs it (a chain, a program, or a page with a place of its own), and says what it could not do, a page that is not one of its sites included. kOpen: `url` opens as a
// typed page does. kNothing: nothing happens, and `problem` says why, for the log.
struct CommandKeyPress {
  enum class Kind { kNothing, kNotOffered, kWaitInBar, kRunner, kOpen };
  Kind kind = Kind::kNothing;
  CommandEntryKeyPlan bar;
  GURL url;
  std::string problem;
};
inline CommandKeyPress PlanCommandKeyPress(const config::CommandEntry& entry, const config::MenuNode* over, const GURL& tab_page, const CommandPlanFacts& facts) {
  CommandKeyPress press;
  const std::vector<config::CommandEntry> none;
  if (facts.off_the_record && config::CommandGivesPageTextToProgram(entry, facts.entries ? *facts.entries : none)) {
    press.kind = CommandKeyPress::Kind::kNotOffered;
    return press;
  }
  press.bar = PlanCommandEntryKey(entry, over, tab_page);
  if (press.bar.bar_waits_for_text) {
    press.kind = CommandKeyPress::Kind::kWaitInBar;
    return press;
  }
  const CommandEntryRun run = PlanCommandEntryRun(&entry, /*runnable=*/true, {}, tab_page, facts);
  switch (run.kind) {
    case CommandEntryRun::Kind::kNothing:
    case CommandEntryRun::Kind::kRebuild:
      press.problem = run.problem;
      break;
    case CommandEntryRun::Kind::kPlaced:
    case CommandEntryRun::Kind::kSteps:
    case CommandEntryRun::Kind::kRun:
      press.kind = CommandKeyPress::Kind::kRunner;
      break;
    case CommandEntryRun::Kind::kOpen:
      press.kind = CommandKeyPress::Kind::kOpen;
      press.url = run.url;
      break;
  }
  return press;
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
  // `callback` runs on every change the service tells of commands.jsonc or local/paths.toml, whether or not the entries came out different (a provider's remembered
  // answers are dropped then).
  base::CallbackListSubscription SubscribeFiles(base::RepeatingClosure callback);

  // Logs, once for each id, why an entry did nothing. A later change of the file makes it say so again.
  void LogRefusedOnce(const std::string& id, const std::string& problem);

  // Tells the config service the programs the entries declare, for config-status.json: kind "command" for each `run` entry and each `run` step of a chain (and of what a
  // provider's Return does), kind "provider" for each provider's own program. What program each is,
  // where it resolves, and why it does not run now (the platform, the Run my programs switch, or what the disk says: CheckProgram, asked about the resolved path, which is
  // the one a run starts). The disk is looked at on a pool thread and
  // the list is handed over when that is done; a later call makes an earlier one's answer stale. Called when the entries or local/paths.toml change and when the switch does.
  void DeclarePrograms();

  // ConfigObserver
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override;

 private:
  friend class base::NoDestructor<CommandFileEntries>;
  CommandFileEntries();
  ~CommandFileEntries() override;

  // Returns whether the entries or their warnings are different from before.
  bool Apply(const config::CommandsResolved& resolved);

  void Declared(uint64_t generation, std::vector<config::ProgramEntry> programs);

  raw_ptr<ConfigService> service_ = nullptr;
  uint64_t declare_generation_ = 0;
  std::vector<config::CommandEntry> entries_;
  std::vector<std::string> warnings_;
  size_t more_warnings_ = 0;
  std::vector<std::string> logged_;
  base::RepeatingClosureList subscribers_;
  base::RepeatingClosureList file_subscribers_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<CommandFileEntries> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_COMMAND_FILE_ENTRIES_H_
