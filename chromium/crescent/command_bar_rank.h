// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <map>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/i18n/case_conversion.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "url/gurl.h"

namespace crescent {
// Command-bar ranking for Crescent rows (pins, open tabs, actions). The scale
// overlaps omnibox relevance (roughly 600-1600) so Crescent rows interleave
// with history/search suggestions instead of always winning or losing.
inline constexpr int kCommandBarNameStartScore = 1400;
inline constexpr int kCommandBarWordStartScore = 1250;
inline constexpr int kCommandBarHostStartScore = 1300;
inline constexpr int kCommandBarSubstringScore = 1050;
inline constexpr int kCommandBarURLSubstringScore = 950;
inline constexpr int kCommandBarAliasScore = 1150;
inline constexpr int kCommandBarActionPrefixScore = 1240;  // < verbatim search 1300
// A page deep in a site, found only by the site's name: below the verbatim
// search (1300), as are all of them. Ten pinned videos for "youtube" had every
// row, and neither youtube.com nor the search had one.
inline constexpr int kCommandBarSearchScore = 1300;  // as the omnibox scores it
inline constexpr int kCommandBarSitePageScore = 1200;
// The site itself ("youtube" -> youtube.com): first when its name was typed
// whole, right under the search while it is being typed.
inline constexpr int kCommandBarSiteScore = 1420;
inline constexpr int kCommandBarSitePartScore = 1290;
// At most this many pages of the typed site stand before the other results.
inline constexpr size_t kCommandBarPagesPerSite = 3;
inline constexpr int kCommandBarCrowdedScore = 600;
inline constexpr int kCommandBarActionWordScore = 1150;

// Row i of a command-bar provider's list scores this less i, as a template with its text does (crescent/command_providers.h).
inline constexpr int kCommandBarProviderScore = kCommandBarNameStartScore + 100;

// The score another result of the bar gets while `rows` rows of a provider are listed: below the last of them, so the provider's rows lead and the bar's own results
// fill the list below. The highest score there is (the entry a key was bound to) keeps its lead.
inline int CommandBarScoreBelowProvider(int score, size_t rows) {
  if (rows == 0 || score == std::numeric_limits<int>::max()) return score;
  return std::min(score, kCommandBarProviderScore - static_cast<int>(rows));
}

inline std::u16string CommandBarFold(std::u16string_view text) {
  std::u16string trimmed;
  base::TrimWhitespace(text, base::TRIM_ALL, &trimmed);
  return base::i18n::ToLower(trimmed);
}

// Host without "www." plus path, which is what people type for a pin.
inline std::u16string CommandBarURLText(const GURL& url) {
  if (!url.is_valid()) return {};
  std::string host(url.host());
  if (host.starts_with("www.")) host = host.substr(4);
  std::string path(url.path());
  if (path == "/") path.clear();
  return CommandBarFold(base::UTF8ToUTF16(host + path));
}

// Scores one label against a folded query. 0 = no match.
inline int CommandBarLabelScore(std::u16string_view query,
                                std::u16string_view label,
                                int start_score,
                                int word_score,
                                int substring_score) {
  if (query.empty()) return 0;
  const auto text = CommandBarFold(label);
  if (text.starts_with(query)) return start_score;
  for (size_t i = text.find(query, 1); i != std::u16string::npos;
       i = text.find(query, i + 1)) {
    const char16_t before = text[i - 1];
    if (!base::IsAsciiAlpha(before) && !base::IsAsciiDigit(before))
      return word_score;
  }
  // Single characters only match at word starts; substrings are noise.
  return query.size() >= 2 && text.find(query) != std::u16string::npos
             ? substring_score
             : 0;
}

// Pins and open tabs match their visible name/title and their saved URL.
inline int CommandBarPageScore(std::u16string_view query,
                               std::u16string_view title,
                               const GURL& url) {
  const int title_score = CommandBarLabelScore(
      query, title, kCommandBarNameStartScore, kCommandBarWordStartScore,
      kCommandBarSubstringScore);
  const auto url_text = CommandBarURLText(url);
  int url_score = 0;
  if (!query.empty() && url_text.starts_with(query)) {
    // The site's own page, or an address typed into its path, against a page that is only somewhere on that site.
    const size_t slash = url_text.find(u'/');
    url_score = slash == std::u16string::npos || query.size() > slash ? kCommandBarHostStartScore : kCommandBarSitePageScore;
  } else if (query.size() >= 3 && url_text.find(query) != std::u16string::npos) {
    url_score = kCommandBarURLSubstringScore;
  }
  return std::max(title_score, url_score);
}

// The site `query` names, of a page the person has (a pin, an open tab, a page of the history): its host without "www.", when the query is the beginning of it; "" otherwise. Not for an address
// with a path, for words, for less than three letters, for a computer's number (127.0.0.1), or for a port of its own (example.com:8080 is another site).
inline std::string CommandBarSite(std::u16string_view query, const GURL& url) {
  if (query.size() < 3 || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.HostIsIPAddress() || url.has_port() || query.find_first_of(u" /") != std::u16string_view::npos) return std::string();
  std::string host(url.host());
  if (host.starts_with("www.")) host = host.substr(4);
  return host.find('.') != std::string::npos && base::UTF8ToUTF16(host).starts_with(query) ? host : std::string();
}

// How the site itself ranks for `query`, which begins `site` (CommandBarSite).
inline int CommandBarSiteScore(std::u16string_view query, const std::string& site) {
  const std::u16string name = base::UTF8ToUTF16(site);
  return name == query || name.substr(0, name.find(u'.')) == query ? kCommandBarSiteScore : kCommandBarSitePartScore;
}

// The site to offer for `query`, of those the person has pages of (host -> how many), and its score: the best match, of equal ones the one with the most pages. Two that are as good as each other
// (docs.google.com and docs.example.com for "docs") say nothing about which is meant: then the search stays first. {"", 0} for none.
inline std::pair<std::string, int> CommandBarBestSite(std::u16string_view query, const std::map<std::string, int>& pages) {
  std::string best;
  int score = 0, count = 0;
  bool tie = false;
  for (const auto& [site, found] : pages) {
    const int its = CommandBarSiteScore(query, site);
    if (its > score || (its == score && found > count)) {
      best = site;
      score = its;
      count = found;
      tie = false;
    } else if (its == score && found == count) {
      tie = true;
    }
  }
  return {best, tie ? std::min(score, kCommandBarSitePartScore) : score};
}

// Whether `url` is the first page of `site`.
inline bool CommandBarIsSitePage(const GURL& url, const std::string& site) {
  return url.is_valid() && url.SchemeIsHTTPOrHTTPS() && CommandBarURLText(url) == base::UTF8ToUTF16(site) && !url.has_query() && !url.has_ref() && !url.has_port();
}

// The pages of one site do not fill the list: of those in `sites` (each candidate's CommandBarSite, "" for one that is none), the best kCommandBarPagesPerSite keep their score. The others are still
// there when there is room.
inline void CommandBarThinSites(std::vector<int>* scores, const std::vector<std::string>& sites) {
  std::vector<size_t> order(std::min(scores->size(), sites.size()));
  std::iota(order.begin(), order.end(), size_t{0});
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return (*scores)[a] > (*scores)[b]; });
  std::map<std::string, size_t> seen;
  for (const size_t index : order) {
    if (!sites[index].empty() && ++seen[sites[index]] > kCommandBarPagesPerSite) (*scores)[index] = std::min((*scores)[index], kCommandBarCrowdedScore);
  }
}

// Whether a suggested address is offered for what was typed. A file on this computer is offered only to someone typing a path or a file: address: history keeps
// every one that was opened, and the numbers and letters in their paths matched anything ("8500 x 5" had a map preview in a temporary folder as its first row,
// which Return would have opened). Files that are pinned or open have rows of their own, and a search of the history (@history) finds the others.
inline bool CommandBarOffersAddress(std::u16string_view typed, const GURL& url) {
  if (!url.SchemeIsFile()) return true;
  const std::u16string query = CommandBarFold(typed);
  if (query.starts_with(u"file:") || query.starts_with(u"/") || query.starts_with(u"~") || query.starts_with(u"\\\\")) return true;
  return query.size() >= 3 && base::IsAsciiAlpha(query[0]) && query[1] == u':' && (query[2] == u'\\' || query[2] == u'/');  // C:\ on Windows
}

// First letters of a label's words ("Show / Hide Sidebar" -> "shs").
inline std::u16string CommandBarInitials(std::u16string_view label) {
  std::u16string initials;
  bool at_start = true;
  for (const char16_t c : CommandBarFold(label)) {
    const bool word = base::IsAsciiAlpha(c) || base::IsAsciiDigit(c);
    if (word && at_start) initials.push_back(c);
    at_start = !word;
  }
  return initials;
}

// Spaces and folders match by name. Even an exact name stays below the
// verbatim search (1300), so typing a word and pressing Enter still searches.
inline int CommandBarPlaceScore(std::u16string_view query, std::u16string_view name) {
  return CommandBarLabelScore(query, name, kCommandBarActionPrefixScore,
                              kCommandBarActionWordScore,
                              query.size() >= 3 ? kCommandBarURLSubstringScore : 0);
}

// Actions match their name at a word start, one of their aliases, or the
// initials of their name (two letters or more).
inline int CommandBarActionScore(std::u16string_view query,
                                 std::u16string_view name,
                                 std::initializer_list<std::u16string_view> aliases) {
  if (query.empty()) return 0;
  // Enter on the default row must not run an action (e.g. "Clear Today") when
  // the user is typing a search: partial matches stay below the omnibox's
  // verbatim search (1300); only the complete action name leads.
  if (CommandBarFold(name) == query) return kCommandBarNameStartScore;
  int score = CommandBarLabelScore(query, name, kCommandBarActionPrefixScore,
                                   kCommandBarActionWordScore,
                                   query.size() >= 3 ? kCommandBarSubstringScore - 100 : 0);
  for (const auto alias : aliases) {
    if (alias.empty()) continue;
    const auto folded = CommandBarFold(alias);
    if (folded.starts_with(query) || (query.size() >= 3 && query.starts_with(folded)))
      score = std::max(score, kCommandBarAliasScore);
  }
  if (query.size() >= 2 && query.find(u' ') == std::u16string_view::npos &&
      CommandBarInitials(name).starts_with(query))
    score = std::max(score, kCommandBarActionWordScore);
  return score;
}

// Where Enter opens a page. The platform accelerator (Cmd on macOS, Ctrl
// elsewhere) opens it in a background tab, with Shift in a new foreground
// tab; Shift alone opens it in Split View. Any other modifier (Option) keeps
// the default: Crescent has no Quick Window.
enum class CommandBarDestination { kDefault, kBackgroundTab, kNewTab, kSplitView };

inline CommandBarDestination CommandBarDestinationFor(bool accelerator, bool shift,
                                                      bool other) {
  if (other) return CommandBarDestination::kDefault;
  if (accelerator) {
    return shift ? CommandBarDestination::kNewTab : CommandBarDestination::kBackgroundTab;
  }
  return shift ? CommandBarDestination::kSplitView : CommandBarDestination::kDefault;
}

// Where an opened page goes: the tab the bar was opened for ("the target": the Start Page of a blank window, the tab Cmd+L edits), or a new tab. Only the default
// destination uses the target, and only in a bar that navigates its target and whose target is still in the window; Cmd, Cmd+Shift and Shift always open somewhere new.
enum class CommandBarOpenPlace { kTargetTab, kNewForegroundTab, kBackgroundTab, kSplitView };
inline CommandBarOpenPlace CommandBarOpenPlaceFor(CommandBarDestination destination, bool navigates_target, bool target_in_window) {
  switch (destination) {
    case CommandBarDestination::kBackgroundTab: return CommandBarOpenPlace::kBackgroundTab;
    case CommandBarDestination::kNewTab: return CommandBarOpenPlace::kNewForegroundTab;
    case CommandBarDestination::kSplitView: return CommandBarOpenPlace::kSplitView;
    case CommandBarDestination::kDefault: break;
  }
  return navigates_target && target_in_window ? CommandBarOpenPlace::kTargetTab : CommandBarOpenPlace::kNewForegroundTab;
}

// Shown on the selected row while the modifiers are held.
inline std::u16string_view CommandBarDestinationHint(CommandBarDestination destination) {
  switch (destination) {
    case CommandBarDestination::kDefault: return u"";
    case CommandBarDestination::kBackgroundTab: return u"Open in Background";
    case CommandBarDestination::kNewTab: return u"Open in New Tab";
    case CommandBarDestination::kSplitView: return u"Open in Split View";
  }
  return u"";
}

// Stable merge: higher score first, original order breaks ties. Returns at
// most `limit` indices into `scores`.
inline std::vector<size_t> CommandBarMergeOrder(const std::vector<int>& scores,
                                                size_t limit) {
  std::vector<size_t> order(scores.size());
  std::iota(order.begin(), order.end(), size_t{0});
  std::stable_sort(order.begin(), order.end(),
                   [&](size_t a, size_t b) { return scores[a] > scores[b]; });
  if (order.size() > limit) order.resize(limit);
  return order;
}

// Like CommandBarMergeOrder, but each index in `reserved` stays in the list:
// one that did not make the cut replaces the lowest-scoring unreserved row.
// Commands, Spaces and folders score below search suggestions on purpose
// (Enter keeps searching); this keeps the best of each findable. No index in
// `held` is replaced: a reserved row with only held and reserved rows to take
// the place of is left out.
inline std::vector<size_t> CommandBarMergeOrderKeeping(const std::vector<int>& scores,
                                                       size_t limit,
                                                       const std::vector<size_t>& reserved,
                                                       const std::vector<size_t>& held = {}) {
  std::vector<size_t> kept = CommandBarMergeOrder(scores, limit);
  auto contains = [](const std::vector<size_t>& list, size_t value) {
    return std::find(list.begin(), list.end(), value) != list.end();
  };
  for (size_t index : reserved) {
    if (index >= scores.size() || contains(kept, index)) continue;
    for (auto it = kept.rbegin(); it != kept.rend(); ++it) {
      if (!contains(reserved, *it) && !contains(held, *it)) {
        *it = index;
        break;
      }
    }
  }
  std::stable_sort(kept.begin(), kept.end(), [&](size_t a, size_t b) {
    return scores[a] != scores[b] ? scores[a] > scores[b] : a < b;
  });
  return kept;
}

// The merge of the bar's typed list. `leading` are the rows the person asked for by name: the rows of a provider, or the row that says why the provider cannot run. Every
// other score is held below them (CommandBarScoreBelowProvider), and a reserved row takes none of their places, however short the list is.
inline std::vector<size_t> CommandBarMergeOrderLed(std::vector<int> scores, size_t limit, const std::vector<size_t>& reserved, const std::vector<size_t>& leading) {
  for (size_t i = 0; i < scores.size(); ++i) {
    if (std::find(leading.begin(), leading.end(), i) == leading.end()) scores[i] = CommandBarScoreBelowProvider(scores[i], leading.size());
  }
  return CommandBarMergeOrderKeeping(scores, limit, reserved, leading);
}

// The search for what was typed is the first or the second row, whatever else matched. `search` is its index, already one of `order` (CommandBarMergeOrderKeeping keeps it). Behind `leading` rows
// that the person asked for by name (CommandBarMergeOrderLed) it is the first or the second of the others.
inline void CommandBarKeepSearchNear(std::vector<size_t>* order, size_t search, size_t leading = 0) {
  const auto at = std::find(order->begin(), order->end(), search);
  if (at == order->end() || static_cast<size_t>(at - order->begin()) < leading + 2) return;
  std::rotate(order->begin() + static_cast<std::ptrdiff_t>(leading) + 1, at, at + 1);
}
}  // namespace crescent
